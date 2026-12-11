#include "cloud_session.h"

#include "settings.h"

#include "plugin_info.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace scp
{

namespace sc = samplecloud;

// --- LatestJobThread -----------------------------------------------------------------------------

void LatestJobThread::Post(std::function<void()> job)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_quit) return;
    m_pending = std::move(job);
    if (!m_thread.joinable()) m_thread = std::thread([this] { Run(); });
    m_cv.notify_one();
}

void LatestJobThread::Stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
        m_pending = nullptr;
        m_cv.notify_one();
    }
    if (m_thread.joinable()) m_thread.join();
}

void LatestJobThread::Run()
{
    for (;;)
    {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] { return m_quit || m_pending; });
            if (m_quit) return;
            job = std::move(m_pending);
            m_pending = nullptr;
        }
        job();
    }
}

// --- JobQueue ------------------------------------------------------------------------------------

void JobQueue::Post(std::function<void()> job)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_quit) return;
    m_jobs.push_back(std::move(job));
    if (!m_thread.joinable()) m_thread = std::thread([this] { Run(); });
    m_cv.notify_one();
}

void JobQueue::Stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
        m_jobs.clear();
        m_cv.notify_one();
    }
    if (m_thread.joinable()) m_thread.join();
}

void JobQueue::Run()
{
    for (;;)
    {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] { return m_quit || !m_jobs.empty(); });
            if (m_quit) return;
            job = std::move(m_jobs.front());
            m_jobs.pop_front();
        }
        job();
    }
}

// --- shared client -------------------------------------------------------------------------------

namespace
{
/// What the player signs in for: the library and downloads, and generating sounds.
std::string SignInScopes() { return sc::ClientConfig{}.scopes + " generate"; }

std::shared_ptr<sc::Client> SharedClient()
{
    // One client per process while any instance uses it; it goes away with the last instance
    // (not at DLL unload, where WinHTTP must not be shut down).
    static std::mutex mutex;
    static std::weak_ptr<sc::Client> weak;
    std::lock_guard<std::mutex> lock(mutex);
    if (auto c = weak.lock()) return c;
    sc::ClientConfig cfg;
    if (const char* api = std::getenv("SAMPLECLOUD_API"); api && *api) cfg.apiBase = api; // development servers
    cfg.clientId = SCP_OAUTH_CLIENT_ID;
    cfg.userAgent = "SampleCloudPlayer/" SCP_VERSION;
    cfg.tokenStore = sc::MakeDefaultTokenStore(SCP_NAME);
    auto c = std::make_shared<sc::Client>(cfg);
    weak = c;
    return c;
}

std::string LowerExt(const std::string& path)
{
    const size_t dot = path.find_last_of('.');
    const size_t slash = path.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
    std::string e = path.substr(dot);
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return e;
}

std::string Stem(const std::string& path)
{
    const size_t slash = path.find_last_of("/\\");
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}

std::string Friendly(const sc::Error& e)
{
    switch (e.kind)
    {
    case sc::Error::Kind::Network: return "Cannot reach sample.cloud (" + e.message + ")";
    case sc::Error::Kind::NotSignedIn: return "Sign in to sample.cloud first";
    case sc::Error::Kind::Cancelled: return "Cancelled";
    default: break;
    }
    if (e.Is("not_available")) return "This is not available for download";
    if (e.Is("revoked")) return "Access to this was revoked";
    if (e.Is("library_locked")) return "The library folder is busy (another download is running)";
    return e.message.empty() ? e.ToString() : e.message;
}
} // namespace

// --- CloudSession --------------------------------------------------------------------------------

CloudSession::CloudSession(std::function<void()> requestMainThread)
    : m_client(SharedClient()), m_requestMainThread(std::move(requestMainThread))
{
    m_accountJobs.Post([this] { CheckAccount(); });
}

CloudSession::~CloudSession()
{
    m_cancelSignIn = true;
    m_cancelInstall = true;
    m_cancelFetch = true;
    m_stopping = true;
    m_sampleFetchJobs.Stop();
    m_sampleSearchJobs.Stop();
    m_genJobs.Stop();
    m_genPollJobs.Stop();
    m_genModelJobs.Stop();
    m_installJobs.Stop();
    m_accountJobs.Stop();
    m_searchJobs.Stop();
    m_libraryJobs.Stop();
    m_infoJobs.Stop();
}

namespace
{
/// Where the catalog entry of an asset is kept for offline use; empty for an id that is not a plain
/// word.
std::filesystem::path AssetCachePath(const std::string& assetId)
{
    if (assetId.empty() || assetId.size() > 64) return {};
    for (unsigned char c : assetId)
        if (!std::isalnum(c) && c != '_' && c != '-') return {};
    return sc::LocalLibrary::DefaultRoot().parent_path() / "cache" / "assets" / (assetId + ".json");
}

bool SafeId(const std::string& id)
{
    if (id.empty() || id.size() > 64) return false;
    for (unsigned char c : id)
        if (!std::isalnum(c) && c != '_' && c != '-') return false;
    return true;
}

std::string JsonString(const nlohmann::json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

/// A program's cover as the server lists it: the JPEG variant at about 300 px.
struct ArtRef
{
    std::string id, url;
    int size = 0;
    int64_t color = -1;
};

std::optional<ArtRef> ArtworkJpeg(const nlohmann::json& asset)
{
    const auto it = asset.find("artwork");
    if (it == asset.end() || !it->is_object()) return std::nullopt;
    const nlohmann::json& a = *it;
    ArtRef r;
    r.id = JsonString(a, "id");
    const std::string tmpl = JsonString(a, "url_template");
    if (!SafeId(r.id) || tmpl.empty()) return std::nullopt;
    if (const auto f = a.find("formats"); f != a.end() && f->is_array())
    {
        bool jpeg = false;
        for (const auto& x : *f) jpeg = jpeg || (x.is_string() && x.get<std::string>() == "jpeg");
        if (!jpeg) return std::nullopt;
    }
    // the smallest size of at least 256 px, else the largest there is
    if (const auto s = a.find("sizes"); s != a.end() && s->is_array())
        for (const auto& x : *s)
            if (x.is_number_integer())
            {
                const int v = x.get<int>();
                if ((r.size < 256 && v > r.size) || (v >= 256 && v < r.size)) r.size = v;
            }
    if (r.size <= 0) return std::nullopt;
    r.url = tmpl;
    auto replace = [&](const std::string& what, const std::string& with) {
        const size_t at = r.url.find(what);
        if (at != std::string::npos) r.url.replace(at, what.size(), with);
    };
    replace("{size}", std::to_string(r.size));
    replace("{format}", "jpeg");
    const std::string color = JsonString(a, "dominant_color");
    if (color.size() == 7 && color[0] == '#') r.color = std::strtoll(color.c_str() + 1, nullptr, 16);
    return r;
}
} // namespace

void CloudSession::LoadAssetInfo(const std::string& assetId)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_view.infoAssetId == assetId) return;
        m_view.infoAssetId = assetId;
        m_view.info.reset();
        m_view.infoLoading = !assetId.empty();
        m_view.infoArtPath.clear();
        m_view.infoArtColor = -1;
    }
    if (assetId.empty()) return;
    m_infoJobs.Post([this, assetId] {
        const std::filesystem::path cache = AssetCachePath(assetId);
        auto publish = [&](std::optional<sc::Asset> a, bool done) {
            Update([&](View& v) {
                if (v.infoAssetId != assetId) return; // another program was loaded meanwhile
                if (a) v.info = std::move(a);
                if (done) v.infoLoading = false;
            });
        };
        // the cover goes to the cache once, next to the asset's data
        auto fetchArt = [&](const nlohmann::json& raw) {
            const auto art = ArtworkJpeg(raw);
            if (!art || cache.empty()) return;
            const std::filesystem::path file = cache.parent_path().parent_path() / "art" / (art->id + "-" + std::to_string(art->size) + ".jpg");
            std::error_code ec;
            if (!std::filesystem::exists(file, ec))
            {
                sc::HttpRequest req;
                req.url = art->url;
                req.timeoutSeconds = 20;
                const auto resp = sc::MakeDefaultTransport()->Send(req);
                if (!resp || !resp->IsSuccess() || resp->body.empty()) return;
                std::filesystem::create_directories(file.parent_path(), ec);
                const auto tmp = std::filesystem::path(file).concat(".tmp");
                {
                    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                    out.write(resp->body.data(), std::streamsize(resp->body.size()));
                    if (!out) return;
                }
                std::filesystem::rename(tmp, file, ec);
                if (ec) return;
            }
            Update([&](View& v) {
                if (v.infoAssetId != assetId) return;
                v.infoArtPath = file.u8string();
                v.infoArtColor = art->color;
            });
        };
        // the copy on disk first, so the display fills in at once and offline
        if (!cache.empty())
        {
            std::ifstream in(cache, std::ios::binary);
            std::stringstream ss;
            ss << in.rdbuf();
            const auto j = nlohmann::json::parse(ss.str(), nullptr, false);
            if (j.is_object())
            {
                publish(sc::ParseAsset(j), false);
                fetchArt(j);
            }
        }
        auto r = m_client->GetAsset(assetId);
        if (r)
        {
            fetchArt(r->raw);
            if (!cache.empty())
            {
                std::error_code ec;
                std::filesystem::create_directories(cache.parent_path(), ec);
                const auto tmp = std::filesystem::path(cache).concat(".tmp");
                {
                    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                    out << r->raw.dump();
                }
                std::filesystem::rename(tmp, cache, ec);
            }
            publish(std::move(*r), true);
        }
        else
            publish(std::nullopt, true);
    });
}

std::string CloudSession::AssetPageUrl(const std::string& assetId) { return "https://sample.cloud/sounds/" + assetId; }

std::string CloudSession::LibraryRoot() { return EffectiveLibraryRoot(); }

void CloudSession::Update(const std::function<void(View&)>& f)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    f(m_view);
}

void CloudSession::HandleSignedOutError(const sc::Error& e)
{
    if (e.kind != sc::Error::Kind::NotSignedIn) return;
    Update([](View& v) {
        v.account = Account::SignedOut;
        v.userName.clear();
        v.library.clear();
        v.libraryLoaded = false;
        v.generations.clear();
        v.genListLoaded = false;
    });
}

void CloudSession::CheckAccount()
{
    if (!m_client->IsSignedIn())
    {
        Update([](View& v) { v.account = Account::SignedOut; });
        return;
    }
    auto me = m_client->Me();
    Update([&](View& v) {
        if (me)
        {
            v.account = Account::SignedIn;
            v.userName = me->name.empty() ? me->handle : me->name;
            v.accountMessage.clear();
            v.scopes = me->scopes;
            v.genNeedsScope = !me->scopes.empty() && std::find(me->scopes.begin(), me->scopes.end(), "generate") == me->scopes.end();
        }
        else if (me.error().kind == sc::Error::Kind::NotSignedIn)
            v.account = Account::SignedOut;
        else
        {
            v.account = Account::SignedIn; // a session is stored; the server is just not reachable now
            v.accountMessage = Friendly(me.error());
        }
    });
}

void CloudSession::SignIn()
{
    m_cancelSignIn = false;
    Update([](View& v) {
        v.account = Account::SigningIn;
        v.userCode.clear();
        v.verificationUrl.clear();
        v.accountMessage.clear();
    });
    m_accountJobs.Post([this] {
        // with "generate"; a server that does not give it to the player yet gets the plain sign-in
        auto da = m_client->StartDeviceAuthorization(SignInScopes());
        if (!da && da.error().Is("invalid_scope")) da = m_client->StartDeviceAuthorization();
        if (!da)
        {
            Update([&](View& v) {
                v.account = Account::SignedOut;
                v.accountMessage = Friendly(da.error());
            });
            return;
        }
        Update([&](View& v) {
            v.userCode = da->userCode;
            v.verificationUrl = da->verificationUriComplete;
        });
        auto r = m_client->WaitForDeviceAuthorization(*da, &m_cancelSignIn);
        if (!r)
        {
            Update([&](View& v) {
                v.account = Account::SignedOut;
                v.userCode.clear();
                v.verificationUrl.clear();
                if (r.error().kind != sc::Error::Kind::Cancelled)
                    v.accountMessage = r.error().Is("access_denied") ? "Sign-in was refused" :
                                       r.error().Is("expired_token") ? "The code expired. Try again." : Friendly(r.error());
            });
            return;
        }
        Update([](View& v) {
            v.userCode.clear();
            v.verificationUrl.clear();
            v.genListLoaded = false; // the generator may open up with the new session
            v.genError.clear();
        });
        CheckAccount();
    });
}

void CloudSession::CancelSignIn() { m_cancelSignIn = true; }

void CloudSession::SignOut()
{
    m_cancelSignIn = true;
    m_accountJobs.Post([this] {
        (void)m_client->SignOut();
        Update([](View& v) {
            v.account = Account::SignedOut;
            v.userName.clear();
            v.library.clear();
            v.libraryLoaded = false;
            v.accountMessage.clear();
            v.scopes.clear();
            v.generations.clear();
            v.genListLoaded = false;
            v.genNeedsScope = false;
            v.genError.clear();
        });
    });
}

void CloudSession::Search(const SearchFilters& filters, bool more)
{
    std::string cursor;
    bool needTaxonomy = false;
    Update([&](View& v) {
        if (more) cursor = v.nextCursor;
        v.filters = filters;
        v.searching = true;
        v.searchError.clear();
        needTaxonomy = v.instrumentTerms.empty();
    });
    m_searchJobs.Post([this, filters, more, cursor, needTaxonomy] {
        // The filter vocabulary, once (a failure leaves the lists empty: plain search still works).
        if (needTaxonomy)
            if (auto tx = m_client->GetTaxonomy("en"))
            {
                auto terms = [&](const char* slug) {
                    std::vector<Term> out;
                    for (const auto& f : *tx)
                        if (f.slug == slug)
                            for (const auto& t : f.terms) out.push_back({t.value, t.label, t.depth});
                    return out;
                };
                auto inst = terms("instrument"), character = terms("character"), genre = terms("genre");
                Update([&](View& v) {
                    v.instrumentTerms = std::move(inst);
                    v.characterTerms = std::move(character);
                    v.genreTerms = std::move(genre);
                });
            }

        sc::AssetQuery q;
        q.q = filters.q;
        q.kind = "program";
        if (!filters.instrument.empty()) q.instruments = {filters.instrument};
        if (!filters.character.empty()) q.attributes = {filters.character};
        if (!filters.genre.empty()) q.genres = {filters.genre};
        // inside a category A to Z, like a sampler's browser; the whole catalog, most popular first
        q.sort = !filters.q.empty() ? "" : (filters.instrument.empty() ? "popular" : "title");
        q.limit = 50;
        q.cursor = cursor;
        // The tree counts what the other filters leave, whatever category is open: with a category
        // open that takes a second request.
        q.includeFacets = !more && filters.instrument.empty();
        auto page = m_client->SearchAssets(q);
        std::optional<sc::Result<sc::Page<sc::Asset>>> counts;
        if (!more && !filters.instrument.empty() && page)
        {
            sc::AssetQuery c = q;
            c.instruments.clear();
            c.includeFacets = true;
            c.limit = 1;
            c.cursor.clear();
            counts = m_client->SearchAssets(c);
        }
        Update([&](View& v) {
            if (v.filters != filters) return; // a newer search is on its way
            v.searching = false;
            v.searched = true;
            if (!page)
            {
                v.searchError = Friendly(page.error());
                return;
            }
            if (!more) v.results.clear();
            for (auto& a : page->items) v.results.push_back(std::move(a));
            v.hasMore = page->hasMore && !page->nextCursor.empty();
            v.nextCursor = page->nextCursor;
            v.total = page->total ? *page->total : -1;
            const sc::Page<sc::Asset>* withFacets = counts ? (*counts ? &**counts : nullptr) : (more ? nullptr : &*page);
            if (withFacets)
            {
                const auto it = withFacets->facets.find("instrument");
                v.instrumentCounts = it != withFacets->facets.end() ? it->second : std::map<std::string, int64_t>{};
                v.allCount = withFacets->total ? *withFacets->total : -1;
            }
        });
    });
}

void CloudSession::LoadLibrary()
{
    Update([](View& v) {
        v.libraryLoading = true;
        v.libraryError.clear();
    });
    m_libraryJobs.Post([this] {
        std::vector<sc::LibraryItem> items;
        sc::LibraryQuery q;
        q.limit = 200;
        for (int page = 0; page < 10; ++page)
        {
            auto r = m_client->Library(q);
            if (!r)
            {
                HandleSignedOutError(r.error());
                Update([&](View& v) {
                    v.libraryLoading = false;
                    v.libraryError = Friendly(r.error());
                });
                return;
            }
            for (auto& item : r->items) items.push_back(std::move(item));
            if (!r->hasMore || r->nextCursor.empty()) break;
            q.cursor = r->nextCursor;
        }
        Update([&](View& v) {
            v.libraryLoading = false;
            v.libraryLoaded = true;
            v.library = std::move(items);
        });
    });
}

void CloudSession::Get(const sc::Target& target, const std::string& title, bool acceptTerms)
{
    m_cancelInstall = false;
    Update([&](View& v) {
        v.installing = true;
        v.installFailed = false;
        v.installTitle = title;
        v.installMessage = "Getting " + title + "...";
        v.progress = {};
        v.termsNeeded = false;
    });
    m_installJobs.Post([this, target, title, acceptTerms] { RunGet(target, title, acceptTerms); });
}

void CloudSession::RunGet(sc::Target target, std::string title, bool acceptTerms)
{
    auto fail = [&](const std::string& msg) {
        Update([&](View& v) {
            v.installing = false;
            v.installFailed = true;
            v.installMessage = msg;
        });
    };

    auto acquired = m_client->Acquire(target, acceptTerms);
    if (!acquired)
    {
        const sc::Error& e = acquired.error();
        if (e.Is("terms_not_accepted"))
        {
            Update([&](View& v) {
                v.installing = false;
                v.installMessage.clear();
                v.termsNeeded = true;
                v.termsUrl = sc::TermsUrl(e).empty() ? "https://sample.cloud/terms" : sc::TermsUrl(e);
                v.termsTarget = target;
                v.termsTitle = title;
            });
            return;
        }
        HandleSignedOutError(e);
        fail(Friendly(e));
        return;
    }

    sc::LocalLibrary library(sc::PathFromUtf8(EffectiveLibraryRoot()), m_client->ApiBase());
    sc::DownloadOptions opt;
    opt.cancel = &m_cancelInstall;
    opt.onProgress = [this](const sc::DownloadProgress& p) { Update([&](View& v) { v.progress = p; }); };
    Update([&](View& v) { v.installMessage = "Downloading " + title + "..."; });
    auto installed = m_client->Install(target, library, opt);
    if (!installed)
    {
        HandleSignedOutError(installed.error());
        fail(Friendly(installed.error()));
        return;
    }

    // Programs that are now on disk, with the asset each .sfz belongs to. Files a program
    // #includes may end in .sfz too (Karoryfer) but are not programs.
    std::vector<ProgramChoice> programs;
    for (const auto& f : installed->manifest.files)
    {
        if (f.IsInclude() || LowerExt(f.path) != ".sfz" || !installed->report.files.count(f.path)) continue;
        auto local = library.FilePath(installed->state, f.path);
        if (!local) continue;
        programs.push_back({sc::PathToUtf8(*local), Stem(f.path), f.assetId});
    }
    std::sort(programs.begin(), programs.end(), [](const ProgramChoice& a, const ProgramChoice& b) { return a.name < b.name; });

    const size_t failed = installed->report.failures.size();
    std::optional<ProgramChoice> load;
    if (target.type == sc::Target::Type::Asset)
    {
        for (const auto& p : programs)
            if (p.assetId == target.id) load = p;
        if (!load && programs.size() == 1) load = programs[0];
    }
    else if (programs.size() == 1)
        load = programs[0];

    Update([&](View& v) {
        v.installing = false;
        v.installFailed = failed > 0;
        if (failed)
            v.installMessage = std::to_string(failed) + " file(s) of " + title + " could not be downloaded: " +
                               Friendly(installed->report.failures[0].error);
        else if (load)
            v.installMessage.clear();
        else if (programs.empty())
            v.installMessage = title + " was downloaded but has no SFZ program";
        else
            v.installMessage.clear();
        if (!load && programs.size() > 1)
        {
            v.packTitle = title;
            v.packPrograms = programs;
        }
        if (v.libraryLoaded) v.libraryLoaded = false; // refresh: it may have gained an item
    });
    if (load)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_load = std::make_pair(load->path, load->assetId);
        }
        if (m_requestMainThread) m_requestMainThread();
    }
}

void CloudSession::AcceptTerms()
{
    sc::Target target;
    std::string title;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_view.termsNeeded) return;
        target = m_view.termsTarget;
        title = m_view.termsTitle;
        m_view.termsNeeded = false;
    }
    Get(target, title, true);
}

void CloudSession::DeclineTerms()
{
    Update([](View& v) { v.termsNeeded = false; });
}

void CloudSession::CancelInstall() { m_cancelInstall = true; }

void CloudSession::ClearPackPrograms()
{
    Update([](View& v) {
        v.packPrograms.clear();
        v.packTitle.clear();
    });
}

void CloudSession::ClearInstallMessage()
{
    Update([](View& v) {
        v.installMessage.clear();
        v.installFailed = false;
    });
}

// --- sound generation ----------------------------------------------------------------------------

namespace
{
/// The file name of a generated sound, without extension: its prompt, cleaned, and the end of its
/// id ("Punchy acoustic kick drum GVFNCH").
std::string GenerationStem(const sc::Generation& g)
{
    std::string prompt = g.prompt;
    // an instrument's prompt has {note} in it
    for (size_t at; (at = prompt.find("{note}")) != std::string::npos;) prompt.erase(at, 6);
    std::string words;
    for (unsigned char c : prompt)
    {
        const bool keep = std::isalnum(c) || c == '-' || c >= 0x80; // letters of any language stay
        if (keep)
            words += char(c);
        else if (!words.empty() && words.back() != ' ')
            words += ' ';
    }
    while (!words.empty() && words.back() == ' ') words.pop_back();
    if (words.size() > 40)
    {
        size_t cut = words.rfind(' ', 40);
        if (cut == std::string::npos || cut < 12) cut = 40;
        while (cut > 0 && (static_cast<unsigned char>(words[cut]) & 0xC0) == 0x80) --cut; // not inside a UTF-8 letter
        words.resize(cut);
        while (!words.empty() && words.back() == ' ') words.pop_back();
    }
    if (words.empty()) words = "Generated";
    std::string tail = g.id.size() > 6 ? g.id.substr(g.id.size() - 6) : g.id;
    for (char& ch : tail)
        if (!std::isalnum(static_cast<unsigned char>(ch))) ch = '_';
    return words + " " + tail;
}

std::filesystem::path GenerationSfz(const sc::Generation& g)
{
    return sc::PathFromUtf8(CloudSession::GeneratedFolder()) / sc::PathFromUtf8(GenerationStem(g) + ".sfz");
}

/// One line of an .sfz comment: no line breaks.
std::string CommentText(std::string s)
{
    for (char& c : s)
        if (c == '\n' || c == '\r') c = ' ';
    return s;
}

/// The file of an instrument's zone `zone`, version `version` (in the folder named like its .sfz)
std::string ZoneFileName(const sc::GenerationZone& zone, size_t version)
{
    std::string note = zone.note.empty() ? std::to_string(zone.key) : zone.note;
    for (char& c : note)
        if (c == '#') c = 's';
    return note + "_" + std::to_string(version + 1) + ".wav";
}

/// An instrument's .sfz: each zone on its keys at its root, tuned by what it is off; round robins
/// take turns (seq_length / seq_position). The notes are in the folder `folder` next to it.
std::string InstrumentSfzText(const sc::Generation& g, const std::string& folder)
{
    std::string s;
    s += "// Generated on sample.cloud with " + CommentText(g.modelName.empty() ? g.model : g.modelName) + "\n";
    s += "// Prompt: " + CommentText(g.prompt) + "\n";
    s += "// " + std::to_string(g.zones.size()) + " notes, each the best of several takes\n";
    s += "// Generation: " + g.id + "\n\n";
    size_t versions = 1;
    for (const auto& z : g.zones) versions = std::max(versions, z.audioUrls.size());
    s += "<global>\nampeg_release=0.3\n";
    if (versions > 1) s += "seq_length=" + std::to_string(versions) + "\n";
    for (const auto& z : g.zones)
        for (size_t r = 0; r < z.audioUrls.size(); ++r)
        {
            s += "\n<region> lokey=" + std::to_string(z.lokey) + " hikey=" + std::to_string(z.hikey) + " pitch_keycenter=" + std::to_string(z.key);
            if (z.cents != 0) s += " tune=" + std::to_string(-z.cents);
            if (versions > 1) s += " seq_position=" + std::to_string(r + 1);
            s += "\nsample=" + folder + "/" + ZoneFileName(z, r) + "\n";
        }
    return s;
}

/// An .sfz that plays the sound across the keyboard, C4 at its own pitch. Short sounds (hits,
/// one-shots) play to their end; longer ones stop when the key is let go.
std::string GenerationSfzText(const sc::Generation& g, const std::string& wavName)
{
    std::string s;
    s += "// Generated on sample.cloud with " + CommentText(g.modelName.empty() ? g.model : g.modelName) + "\n";
    s += "// Prompt: " + CommentText(g.prompt) + "\n";
    if (g.seed) s += "// Seed: " + std::to_string(*g.seed) + "\n";
    s += "// Generation: " + g.id + "\n\n";
    s += "<region>\nsample=" + wavName + "\nlokey=0 hikey=127 pitch_keycenter=60\n";
    const double seconds = g.durationMs > 0 ? double(g.durationMs) / 1000.0 : g.seconds;
    if (seconds > 0 && seconds <= 3.0)
        s += "loop_mode=one_shot\n";
    else
        s += "ampeg_release=0.3\n";
    return s;
}
} // namespace

std::string CloudSession::GeneratedFolder() { return sc::PathToUtf8(sc::PathFromUtf8(EffectiveLibraryRoot()) / "Generated"); }

void CloudSession::SetGenerationError(View& v, const sc::Error& e)
{
    if (e.kind == sc::Error::Kind::Api && e.status == 403 && e.message.find("scope") != std::string::npos)
    {
        v.genNeedsScope = true;
        v.genError.clear();
        return;
    }
    v.genError = Friendly(e);
}

void CloudSession::ClearGenerationError()
{
    Update([](View& v) { v.genError.clear(); });
}

void CloudSession::LoadGenerationModels()
{
    Update([](View& v) {
        v.genModelsLoading = true;
        v.genModelsError.clear();
    });
    m_genModelJobs.Post([this] {
        auto r = m_client->GenerationModels(kGenerationPurpose);
        Update([&](View& v) {
            v.genModelsLoading = false;
            if (r)
                v.genModels = std::move(*r);
            else
                v.genModelsError = Friendly(r.error());
        });
    });
}

void CloudSession::LoadGenerations()
{
    Update([](View& v) { v.genListLoading = true; });
    m_genJobs.Post([this] {
        auto r = m_client->ListGenerations(30);
        if (!r) HandleSignedOutError(r.error());
        std::map<std::string, std::string> files;
        if (r)
            for (const auto& g : r->items)
            {
                std::error_code ec;
                const auto sfz = GenerationSfz(g);
                if (std::filesystem::exists(sfz, ec)) files[g.id] = sc::PathToUtf8(sfz);
            }
        bool pending = false;
        Update([&](View& v) {
            v.genListLoading = false;
            v.genListLoaded = true;
            if (!r)
            {
                SetGenerationError(v, r.error());
                return;
            }
            v.generations = std::move(r->items);
            v.genUsage = r->usage;
            v.genFiles = std::move(files);
            for (const auto& g : v.generations) pending = pending || g.Pending();
        });
        if (pending) StartGenerationPolling();
    });
}

void CloudSession::Generate(const sc::GenerationRequest& request)
{
    Update([](View& v) {
        v.genStarting = true;
        v.genError.clear();
    });
    m_genJobs.Post([this, request] {
        auto r = m_client->CreateGeneration(request);
        if (!r) HandleSignedOutError(r.error());
        Update([&](View& v) {
            v.genStarting = false;
            if (!r)
            {
                SetGenerationError(v, r.error());
                return;
            }
            v.generations.insert(v.generations.begin(), *r);
            v.genUsage.usedToday += request.zones ? std::max(1, request.zones->Count()) : 1;
            v.genUsage.pending++;
        });
        if (r) StartGenerationPolling();
    });
}

void CloudSession::DeleteGeneration(const std::string& id)
{
    m_genJobs.Post([this, id] {
        auto r = m_client->DeleteGeneration(id);
        Update([&](View& v) {
            if (!r && r.error().status != 404)
            {
                SetGenerationError(v, r.error());
                return;
            }
            v.generations.erase(std::remove_if(v.generations.begin(), v.generations.end(), [&](const sc::Generation& g) { return g.id == id; }),
                                v.generations.end());
        });
    });
}

void CloudSession::LoadGeneration(const std::string& id)
{
    std::optional<sc::Generation> gen;
    std::string known;
    Update([&](View& v) {
        for (const auto& g : v.generations)
            if (g.id == id) gen = g;
        if (const auto it = v.genFiles.find(id); it != v.genFiles.end()) known = it->second;
        if (gen && known.empty()) v.genFetchingId = id;
        v.genError.clear();
    });
    if (!gen) return;
    std::error_code ec;
    if (!known.empty() && std::filesystem::exists(sc::PathFromUtf8(known), ec))
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_load = std::make_pair(known, std::string());
        }
        if (m_requestMainThread) m_requestMainThread();
        return;
    }
    Update([&](View& v) { v.genFetchingId = id; });
    m_genJobs.Post([this, g = *gen] {
        const std::filesystem::path sfz = GenerationSfz(g);
        const std::filesystem::path wav = std::filesystem::path(sfz).replace_extension(".wav");
        // an instrument: its notes into a folder named like the .sfz
        const std::filesystem::path folder = std::filesystem::path(sfz).replace_extension();
        sc::Result<void> r;
        if (g.zones.empty())
            r = m_client->DownloadGenerationAudio(g, wav, &m_stopping);
        else
            for (size_t z = 0; z < g.zones.size() && r; ++z)
                for (size_t v = 0; v < g.zones[z].audioUrls.size() && r; ++v)
                    r = m_client->DownloadGenerationZone(g, z, v, folder / sc::PathFromUtf8(ZoneFileName(g.zones[z], v)), &m_stopping);
        std::string error;
        if (r)
        {
            const auto tmp = std::filesystem::path(sfz).concat(".tmp");
            {
                std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                out << (g.zones.empty() ? GenerationSfzText(g, sc::PathToUtf8(wav.filename())) : InstrumentSfzText(g, sc::PathToUtf8(folder.filename())));
                if (!out) error = "Cannot write " + sc::PathToUtf8(sfz);
            }
            std::error_code ec;
            if (error.empty()) std::filesystem::rename(tmp, sfz, ec);
            if (ec) error = "Cannot write " + sc::PathToUtf8(sfz);
        }
        const std::string sfzPath = sc::PathToUtf8(sfz);
        Update([&](View& v) {
            v.genFetchingId.clear();
            if (!r)
                SetGenerationError(v, r.error());
            else if (!error.empty())
                v.genError = error;
            else
                v.genFiles[g.id] = sfzPath;
        });
        if (r && error.empty())
        {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_load = std::make_pair(sfzPath, std::string());
            }
            if (m_requestMainThread) m_requestMainThread();
        }
    });
}

void CloudSession::StartGenerationPolling()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_polling) return;
        m_polling = true;
    }
    m_genPollJobs.Post([this] { PollGenerations(); });
}

void CloudSession::PollGenerations()
{
    for (;;)
    {
        for (int i = 0; i < 20; ++i) // two seconds, a quick exit when the plugin goes away
        {
            if (m_stopping) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        std::vector<std::string> pending;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& g : m_view.generations)
                if (g.Pending()) pending.push_back(g.id);
            if (pending.empty() || m_view.account != Account::SignedIn)
            {
                m_polling = false;
                return;
            }
        }
        bool finished = false;
        for (const auto& id : pending)
        {
            if (m_stopping) return;
            auto r = m_client->GetGeneration(id);
            if (!r)
            {
                HandleSignedOutError(r.error());
                if (r.error().status == 404) // deleted elsewhere
                    Update([&](View& v) {
                        v.generations.erase(std::remove_if(v.generations.begin(), v.generations.end(), [&](const sc::Generation& g) { return g.id == id; }),
                                            v.generations.end());
                    });
                continue;
            }
            finished = finished || !r->Pending();
            Update([&](View& v) {
                for (auto& g : v.generations)
                    if (g.id == id) g = *r;
            });
        }
        if (finished) // the usage counts changed
            if (auto list = m_client->ListGenerations(1)) Update([&](View& v) { v.genUsage = list->usage; });
    }
}

std::optional<std::pair<std::string, std::string>> CloudSession::TakeLoad()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto r = std::move(m_load);
    m_load.reset();
    return r;
}

// --- sounds for a new instrument ------------------------------------------------------------

void CloudSession::SearchSamples(const std::string& query, bool oneShots, bool more)
{
    std::string cursor;
    const std::string key = query + (oneShots ? "\n1" : "\n0");
    Update([&](View& v) {
        if (more) cursor = v.sampleCursor;
        v.sampleQuery = key;
        v.sampleSearching = true;
        v.sampleError.clear();
    });
    m_sampleSearchJobs.Post([this, query, oneShots, more, cursor, key] {
        sc::AssetQuery q;
        q.q = query;
        q.kind = "sample";
        if (oneShots) q.sampleType = "one_shot";
        q.sort = query.empty() ? "popular" : "";
        q.limit = 50;
        q.cursor = cursor;
        auto page = m_client->SearchAssets(q);
        Update([&](View& v) {
            if (v.sampleQuery != key) return; // a newer search is on its way
            v.sampleSearching = false;
            v.sampleSearched = true;
            if (!page)
            {
                v.sampleError = Friendly(page.error());
                return;
            }
            if (!more) v.sampleResults.clear();
            for (auto& a : page->items) v.sampleResults.push_back(std::move(a));
            v.sampleHasMore = page->hasMore;
            v.sampleCursor = page->nextCursor;
            v.sampleTotal = page->total ? *page->total : -1;
        });
    });
}

int CloudSession::DetectedPitch(const sc::Asset& a)
{
    // sample.cloud's analysis, when it is sure; never for drums, whose "pitch" is not a note
    for (const auto& i : a.instruments)
        if (i.rfind("drums", 0) == 0 || i.rfind("percussion", 0) == 0) return -1;
    const auto f = a.raw.find("features");
    if (f == a.raw.end() || !f->is_object()) return -1;
    const auto midi = f->find("pitch_midi"), conf = f->find("pitch_confidence");
    if (midi == f->end() || !midi->is_number() || conf == f->end() || !conf->is_number() || conf->get<double>() < 0.9) return -1;
    const long n = std::lround(midi->get<double>());
    return n >= 0 && n <= 127 ? int(n) : -1;
}

std::string CloudSession::CreditOf(const sc::Asset& a)
{
    if (!a.attribution.empty()) return CommentText(a.attribution);
    std::string c = a.title;
    if (!a.author.empty()) c += " by " + a.author;
    if (a.license && !a.license->title.empty()) c += " (" + a.license->title + ")";
    c += ", sample.cloud";
    return CommentText(c);
}

void CloudSession::FetchSamples(std::vector<SampleRequest> items, bool acceptTerms)
{
    if (items.empty()) return;
    m_cancelFetch = false;
    Update([&](View& v) {
        v.samplesFetching = true;
        v.samplesDone = 0;
        v.samplesTotal = int(items.size());
        v.samplesMessage.clear();
        v.samplesFailed = false;
        v.sampleTermsNeeded = false;
    });
    m_sampleFetchJobs.Post([this, items = std::move(items), acceptTerms] {
        std::vector<FetchedSample> got;
        std::string failure;
        sc::LocalLibrary library(sc::PathFromUtf8(EffectiveLibraryRoot()), m_client->ApiBase());
        std::vector<sc::Generation> generations;
        Update([&](View& v) { generations = v.generations; });
        for (size_t i = 0; i < items.size() && !m_cancelFetch && !m_stopping; ++i)
        {
            const SampleRequest& it = items[i];
            if (it.generation)
            {
                // a generated sound: its WAV next to the .sfz the Generate page writes
                std::optional<sc::Generation> gen;
                for (const auto& g : generations)
                    if (g.id == it.id) gen = g;
                if (!gen)
                {
                    failure = it.title + " is no longer on sample.cloud";
                    continue;
                }
                const auto wav = std::filesystem::path(GenerationSfz(*gen)).replace_extension(".wav");
                std::error_code ec;
                if (!std::filesystem::exists(wav, ec))
                {
                    std::filesystem::create_directories(wav.parent_path(), ec);
                    auto r = m_client->DownloadGenerationAudio(*gen, wav, &m_cancelFetch);
                    if (!r)
                    {
                        HandleSignedOutError(r.error());
                        failure = it.title + ": " + Friendly(r.error());
                        continue;
                    }
                }
                got.push_back({sc::PathToUtf8(wav), it.title, it.credit, it.pitch});
            }
            else
            {
                const auto target = sc::Target::Asset(it.id);
                auto acquired = m_client->Acquire(target, acceptTerms);
                if (!acquired)
                {
                    const sc::Error& e = acquired.error();
                    if (e.Is("terms_not_accepted"))
                    {
                        // ask, then start again with all of them (what is on disk is not fetched again)
                        std::lock_guard<std::mutex> lock(m_mutex);
                        m_fetchAfterTerms = items;
                        m_view.samplesFetching = false;
                        m_view.sampleTermsNeeded = true;
                        m_view.sampleTermsUrl = sc::TermsUrl(e).empty() ? "https://sample.cloud/terms" : sc::TermsUrl(e);
                        return;
                    }
                    HandleSignedOutError(e);
                    failure = it.title + ": " + Friendly(e);
                    if (e.kind == sc::Error::Kind::NotSignedIn) break;
                    continue;
                }
                sc::DownloadOptions opt;
                opt.cancel = &m_cancelFetch;
                auto installed = m_client->Install(target, library, opt);
                if (!installed || installed->MainFile().empty())
                {
                    if (!installed) HandleSignedOutError(installed.error());
                    failure = it.title + ": " + (installed ? std::string("no audio file in it") : Friendly(installed.error()));
                    continue;
                }
                got.push_back({sc::PathToUtf8(installed->MainFile()), it.title, it.credit, it.pitch});
            }
            Update([&](View& v) { v.samplesDone = int(i + 1); });
        }
        const bool cancelled = m_cancelFetch.load();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_view.samplesFetching = false;
            m_view.samplesFailed = !failure.empty();
            m_view.samplesMessage = cancelled ? std::string() : failure;
            if (m_view.libraryLoaded) m_view.libraryLoaded = false; // it may have gained items
            if (!cancelled)
                for (auto& g : got) m_fetched.push_back(std::move(g));
        }
        if (!cancelled && !got.empty() && m_requestMainThread) m_requestMainThread();
    });
}

void CloudSession::AcceptSampleTerms()
{
    std::vector<SampleRequest> items;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        items = std::move(m_fetchAfterTerms);
        m_fetchAfterTerms.clear();
        m_view.sampleTermsNeeded = false;
    }
    FetchSamples(std::move(items), true);
}

void CloudSession::DeclineSampleTerms()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_fetchAfterTerms.clear();
    m_view.sampleTermsNeeded = false;
}

void CloudSession::CancelFetchSamples() { m_cancelFetch = true; }

void CloudSession::ClearSamplesMessage()
{
    Update([](View& v) {
        v.samplesMessage.clear();
        v.samplesFailed = false;
    });
}

std::vector<CloudSession::FetchedSample> CloudSession::TakeFetchedSamples()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<FetchedSample> out = std::move(m_fetched);
    m_fetched.clear();
    return out;
}

} // namespace scp
