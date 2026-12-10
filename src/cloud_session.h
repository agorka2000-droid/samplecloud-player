#pragma once
// CloudSession: the sample.cloud side of one plugin instance. Sign-in, catalog search, the user's
// library and downloads run on background threads; the editor reads a snapshot (View) under a lock
// and calls the methods below. A downloaded program is handed to the plugin through
// requestMainThread + TakeLoad() on the main thread.
//
// All instances in a process share one samplecloud::Client (and the OS credential store), so
// signing in once signs in every instance and every plugin format.

#include <samplecloud/samplecloud.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace scp
{

/// One background thread for one kind of job; a new job replaces one that has not started yet.
class LatestJobThread
{
public:
    LatestJobThread() = default;
    ~LatestJobThread() { Stop(); }
    LatestJobThread(const LatestJobThread&) = delete;
    LatestJobThread& operator=(const LatestJobThread&) = delete;

    void Post(std::function<void()> job);
    void Stop();

private:
    void Run();

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::function<void()> m_pending;
    bool m_quit = false;
    std::thread m_thread;
};

/// One background thread that runs jobs in the order they were posted.
class JobQueue
{
public:
    JobQueue() = default;
    ~JobQueue() { Stop(); }
    JobQueue(const JobQueue&) = delete;
    JobQueue& operator=(const JobQueue&) = delete;

    void Post(std::function<void()> job);
    void Stop();

private:
    void Run();

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<std::function<void()>> m_jobs;
    bool m_quit = false;
    std::thread m_thread;
};

class CloudSession
{
public:
    enum class Account
    {
        Checking,
        SignedOut,
        SigningIn,
        SignedIn,
    };

    /// What the catalog search asks for. Values are taxonomy values ("drums/kick",
    /// "character:bright", "ambient"); empty = any.
    struct SearchFilters
    {
        std::string q;
        std::string instrument;
        std::string character;
        std::string genre;
        bool operator==(const SearchFilters& o) const
        {
            return q == o.q && instrument == o.instrument && character == o.character && genre == o.genre;
        }
        bool operator!=(const SearchFilters& o) const { return !(*this == o); }
    };

    /// A filter term, in tree order (subterms follow their parent, one level deeper).
    struct Term
    {
        std::string value;
        std::string label;
        int depth = 0;
    };

    /// A sound to fetch for a new instrument: a catalog sample or one of the user's generations.
    struct SampleRequest
    {
        std::string id;          ///< "ast_..." or "gen_..."
        bool generation = false;
        std::string title;       ///< its name in the instrument
        std::string credit;      ///< for the .sfz's header
        int pitch = -1;          ///< the note heard in it; -1 if none
    };
    /// A fetched one, on this computer.
    struct FetchedSample
    {
        std::string path; ///< UTF-8
        std::string title;
        std::string credit;
        int pitch = -1;
    };

    struct ProgramChoice
    {
        std::string path; ///< UTF-8
        std::string name;
        std::string assetId;
    };

    /// What the editor shows. Read it only inside Read().
    struct View
    {
        Account account = Account::Checking;
        std::string userName;
        std::string userCode;        ///< while signing in
        std::string verificationUrl; ///< while signing in, with the code filled in
        std::string accountMessage;  ///< last sign-in problem

        // catalog search
        SearchFilters filters; ///< of the search shown (or running)
        std::vector<Term> instrumentTerms, characterTerms, genreTerms; ///< empty until loaded
        /// Programs per instrument term for the search without its instrument filter, like the
        /// web keyboard's tree; allCount: all of them. Empty / -1 until counted.
        std::map<std::string, int64_t> instrumentCounts;
        int64_t allCount = -1;
        bool searching = false;
        bool searched = false;
        std::vector<samplecloud::Asset> results;
        bool hasMore = false;
        std::string nextCursor;
        int64_t total = -1;
        std::string searchError;

        // the user's library
        bool libraryLoading = false;
        bool libraryLoaded = false;
        std::vector<samplecloud::LibraryItem> library;
        std::string libraryError;

        // get + download
        bool installing = false;
        std::string installTitle;
        samplecloud::DownloadProgress progress;
        std::string installMessage;
        bool installFailed = false;

        // terms the user has to accept before the first download
        bool termsNeeded = false;
        std::string termsUrl;
        samplecloud::Target termsTarget;
        std::string termsTitle;

        // programs of a downloaded pack, for the user to pick one
        std::string packTitle;
        std::vector<ProgramChoice> packPrograms;

        // what sample.cloud says about the loaded program (author, links, license, size)
        std::string infoAssetId;
        std::optional<samplecloud::Asset> info;
        bool infoLoading = false;
        /// Its cover (its own or its pack's) as a JPEG in the cache, once there; empty if it has none.
        std::string infoArtPath;
        /// The cover's main color (0xRRGGBB), -1 if unknown.
        int64_t infoArtColor = -1;

        /// Scopes of the session (from /v1/me); empty if unknown.
        std::vector<std::string> scopes;

        // sound generation
        std::vector<samplecloud::GenerationModel> genModels; ///< empty until loaded
        bool genModelsLoading = false;
        std::string genModelsError;
        std::vector<samplecloud::Generation> generations; ///< newest first
        samplecloud::GenerationUsage genUsage;
        bool genListLoading = false;
        bool genListLoaded = false;
        bool genStarting = false;
        std::string genError;
        /// The session was signed in without the "generate" scope: sign in again to generate.
        bool genNeedsScope = false;
        std::string genFetchingId; ///< the generation whose audio is downloading to be loaded
        std::map<std::string, std::string> genFiles; ///< generation id -> its .sfz on this computer (UTF-8)

        // samples for a new instrument (a search of their own, apart from Browse's)
        std::string sampleQuery; ///< of the search shown (or running): text, a line break, 1 for one-shots
        bool sampleSearching = false;
        bool sampleSearched = false;
        std::vector<samplecloud::Asset> sampleResults;
        bool sampleHasMore = false;
        std::string sampleCursor;
        int64_t sampleTotal = -1;
        std::string sampleError;
        bool samplesFetching = false;
        int samplesDone = 0, samplesTotal = 0;
        std::string samplesMessage; ///< what could not be fetched
        bool samplesFailed = false;
        bool sampleTermsNeeded = false;
        std::string sampleTermsUrl;
    };

    /// requestMainThread: asks the host for a main-thread callback (clap_host::request_callback);
    /// called from worker threads.
    explicit CloudSession(std::function<void()> requestMainThread);
    ~CloudSession();
    CloudSession(const CloudSession&) = delete;
    CloudSession& operator=(const CloudSession&) = delete;

    template <class F>
    void Read(F&& f)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        f(static_cast<const View&>(m_view));
    }

    void SignIn();
    void CancelSignIn();
    void SignOut();
    void Search(const SearchFilters& filters, bool more);
    void LoadLibrary();
    /// Gets the program (or pack) into the user's library, downloads it and loads it.
    void Get(const samplecloud::Target& target, const std::string& title, bool acceptTerms = false);
    void AcceptTerms();
    void DeclineTerms();
    void CancelInstall();
    void ClearPackPrograms();
    void ClearInstallMessage();
    /// Gets the catalog entry of a program into View::info: from the cache on disk at once, then
    /// fresh from sample.cloud. Cheap to call every frame with the same id.
    void LoadAssetInfo(const std::string& assetId);

    /// Main thread: a downloaded program to load, as {path, assetId}.
    std::optional<std::pair<std::string, std::string>> TakeLoad();

    // --- sound generation (sample.cloud's generator: the site's models and daily limit) -------
    void LoadGenerationModels();
    void LoadGenerations();
    void Generate(const samplecloud::GenerationRequest& request);
    /// Deletes it on sample.cloud; a copy on this computer stays.
    void DeleteGeneration(const std::string& id);
    /// Downloads the sound (once), writes an .sfz that plays it across the keyboard and loads it.
    void LoadGeneration(const std::string& id);
    void ClearGenerationError();
    /// Where generated sounds are kept: "Generated" in the downloads folder.
    static std::string GeneratedFolder();
    /// What the player tells the server its sounds are for: the server may leave out models that
    /// make no sense in a sampler (loops, for one).
    static constexpr const char* kGenerationPurpose = "sfz-player";

    // --- sounds for a new instrument ---------------------------------------------------------
    /// Catalog samples (one-shots, or loops too), into View::sample*.
    void SearchSamples(const std::string& query, bool oneShots, bool more);
    /// Gets them into the library (or downloads the generations) for TakeFetchedSamples.
    void FetchSamples(std::vector<SampleRequest> items, bool acceptTerms = false);
    void AcceptSampleTerms();
    void DeclineSampleTerms();
    void CancelFetchSamples();
    void ClearSamplesMessage();
    /// Main thread: the samples fetched since the last call.
    std::vector<FetchedSample> TakeFetchedSamples();
    /// The note sample.cloud heard in a sample, if it is sure and it is not a drum; else -1.
    static int DetectedPitch(const samplecloud::Asset& a);
    /// Who made it, as one line: its attribution, else title, author and license.
    static std::string CreditOf(const samplecloud::Asset& a);

    static std::string AssetPageUrl(const std::string& assetId);
    static std::string LibraryRoot();

private:
    void CheckAccount();
    void Update(const std::function<void(View&)>& f);
    void HandleSignedOutError(const samplecloud::Error& e);
    void RunGet(samplecloud::Target target, std::string title, bool acceptTerms);
    /// Polls queued and running generations every two seconds until none is left.
    void StartGenerationPolling();
    void PollGenerations();
    /// The error of a generation call, for the view (and the scope flag on a 403 about it).
    void SetGenerationError(View& v, const samplecloud::Error& e);

    std::shared_ptr<samplecloud::Client> m_client;
    std::function<void()> m_requestMainThread;

    std::mutex m_mutex;
    View m_view;
    std::optional<std::pair<std::string, std::string>> m_load;

    std::atomic<bool> m_cancelSignIn{false};
    std::atomic<bool> m_cancelInstall{false};
    std::atomic<bool> m_cancelFetch{false};
    std::vector<FetchedSample> m_fetched;           ///< guarded by m_mutex
    std::vector<SampleRequest> m_fetchAfterTerms;   ///< guarded by m_mutex
    std::atomic<bool> m_stopping{false};
    bool m_polling = false; ///< a poll loop runs (guarded by m_mutex)

    // Last members: destroyed (stopped and joined) first.
    LatestJobThread m_accountJobs, m_searchJobs, m_libraryJobs, m_installJobs, m_infoJobs, m_genModelJobs, m_genPollJobs, m_sampleSearchJobs;
    JobQueue m_sampleFetchJobs;
    JobQueue m_genJobs;
};

} // namespace scp
