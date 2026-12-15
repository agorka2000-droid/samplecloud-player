#include "sfz_engine.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <system_error>

namespace scp
{

namespace
{
/// The sample files the regions play (paths relative to the .sfz's folder, default_path included):
/// how many, how many are missing, their size on disk and formats.
void CountSampleFiles(SfzEngine::Info& info, const std::vector<sfz::Sfizz::RegionSummary>& regions, const std::filesystem::path& folder,
                      std::vector<std::string>& missing)
{
    std::set<std::string> files;
    for (const auto& r : regions)
        if (!r.generator && !r.sample.empty()) files.insert(r.sample);
    std::set<std::string> formats;
    for (const std::string& f : files)
    {
        std::error_code ec;
#if defined(__cpp_char8_t)
        const std::filesystem::path rel(reinterpret_cast<const char8_t*>(f.c_str()));
#else
        const std::filesystem::path rel = std::filesystem::u8path(f);
#endif
        const std::filesystem::path p = rel.is_absolute() ? rel : folder / rel;
        const auto size = std::filesystem::file_size(p, ec);
        if (ec)
        {
            info.missingSampleFiles++;
            missing.push_back(f); // in order: files is a set
            continue;
        }
        info.sampleBytes += int64_t(size);
        const auto u8 = p.extension().u8string();
        std::string ext(u8.begin(), u8.end());
        if (!ext.empty()) ext.erase(0, 1); // the dot
        for (char& c : ext) c = char(std::toupper(static_cast<unsigned char>(c)));
        if (!ext.empty()) formats.insert(ext);
    }
    info.sampleFiles = int(files.size());
    for (const std::string& f : formats) info.sampleFormats += (info.sampleFormats.empty() ? "" : ", ") + f;
}

bool ReadFileText(const std::filesystem::path& p, std::string& out)
{
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

std::filesystem::path U8(const std::string& s)
{
#if defined(__cpp_char8_t)
    return std::filesystem::path(reinterpret_cast<const char8_t*>(s.c_str()));
#else
    return std::filesystem::u8path(s);
#endif
}

std::string GenericU8(const std::filesystem::path& p)
{
    const auto u = p.generic_u8string();
    return std::string(u.begin(), u.end());
}
} // namespace

SfzEngine::SfzEngine() : m_pool([this](uint64_t generation) { NotesRendered(generation); })
{
    m_thread = std::thread([this] { LoaderThread(); });
}

SfzEngine::~SfzEngine()
{
    m_pool.Cancel();
    {
        std::lock_guard<std::mutex> lk(m_queueMutex);
        m_quit = true;
    }
    m_queueCv.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

void SfzEngine::Configure(double sampleRate, uint32_t maxFrames)
{
    std::lock_guard<std::mutex> lk(m_renderMutex);
    m_synth.setSampleRate(float(sampleRate));
    m_synth.setSamplesPerBlock(int(std::max<uint32_t>(maxFrames, 1)));
}

void SfzEngine::RequestLoad(const std::string& utf8Path)
{
    {
        std::lock_guard<std::mutex> lk(m_infoMutex);
        m_requestedPath = utf8Path;
        m_info.path = utf8Path;
        m_info.status = utf8Path.empty() ? Status::Empty : Status::Loading;
        m_info.error.clear();
    }
    {
        std::lock_guard<std::mutex> lk(m_queueMutex);
        m_pendingPath = utf8Path;
        m_hasRequest = true;
        m_busy.store(true, std::memory_order_release);
    }
    m_queueCv.notify_all();
}

void SfzEngine::WaitIdle()
{
    std::unique_lock<std::mutex> lk(m_queueMutex);
    m_idleCv.wait(lk, [this] { return !m_busy.load(std::memory_order_acquire); });
}

SfzEngine::Info SfzEngine::GetInfo() const
{
    std::lock_guard<std::mutex> lk(m_infoMutex);
    return m_info;
}

std::string SfzEngine::RequestedPath() const
{
    std::lock_guard<std::mutex> lk(m_infoMutex);
    return m_requestedPath;
}

void SfzEngine::SetNoteSettings(const NoteSettings& s)
{
    std::string path;
    {
        std::lock_guard<std::mutex> lk(m_infoMutex);
        if (s == m_noteSettings) return;
        m_noteSettings = s;
        path = m_requestedPath;
    }
    if (!path.empty()) RequestLoad(path);
}

NoteSettings SfzEngine::GetNoteSettings() const
{
    std::lock_guard<std::mutex> lk(m_infoMutex);
    return m_noteSettings;
}

std::shared_ptr<const std::vector<NoteOrigin>> SfzEngine::NoteOrigins(uint32_t& serial) const
{
    std::lock_guard<std::mutex> lk(m_infoMutex);
    serial = m_originsSerial;
    return m_origins;
}

void SfzEngine::NotesRendered(uint64_t generation)
{
    {
        std::lock_guard<std::mutex> lk(m_queueMutex);
        m_hasNotes = true;
        m_notesGeneration = generation;
        m_busy.store(true, std::memory_order_release);
    }
    m_queueCv.notify_all();
}

void SfzEngine::LoaderThread()
{
    std::unique_lock<std::mutex> lk(m_queueMutex);
    for (;;)
    {
        m_queueCv.wait(lk, [this] { return m_quit || m_hasRequest || m_hasNotes; });
        if (m_quit) break;
        if (m_hasRequest)
        {
            const std::string path = m_pendingPath;
            m_hasRequest = false;
            m_hasNotes = false; // the load plans its own
            lk.unlock();
            DoLoad(path);
            lk.lock();
        }
        else
        {
            const uint64_t generation = m_notesGeneration;
            m_hasNotes = false;
            lk.unlock();
            DoNotes(generation);
            lk.lock();
        }
        if (!m_hasRequest && !m_hasNotes)
        {
            m_busy.store(false, std::memory_order_release);
            m_idleCv.notify_all();
        }
    }
    m_busy.store(false, std::memory_order_release);
    m_idleCv.notify_all();
}

void SfzEngine::DoLoad(const std::string& path)
{
    Info info;
    info.path = path;

    m_pool.Cancel(); // the renders of the last load are of no use now
    {
        std::lock_guard<std::mutex> lk(m_infoMutex);
        m_plan.reset();
    }

    if (path.empty())
    {
        std::lock_guard<std::mutex> render(m_renderMutex);
        m_synth.loadSfzString("empty.sfz", "");
        ++m_synthSerial;
        info.status = Status::Empty;
    }
    else
    {
        std::error_code ec;
#if defined(__cpp_char8_t)
        const std::filesystem::path fsPath(reinterpret_cast<const char8_t*>(path.c_str()));
#else
        const std::filesystem::path fsPath = std::filesystem::u8path(path);
#endif
        if (!std::filesystem::is_regular_file(fsPath, ec))
        {
            info.status = Status::Failed;
            info.error = "File not found";
        }
        else
        {
            std::lock_guard<std::mutex> render(m_renderMutex);
            const bool ok = m_synth.loadSfzFile(path);
            ++m_synthSerial;
            info.regions = m_synth.getNumRegions();
            info.groups = m_synth.getNumGroups();
            info.masters = m_synth.getNumMasters();
            info.curves = m_synth.getNumCurves();
            info.preloadedSamples = m_synth.getNumPreloadedSamples();
            info.unknownOpcodes = m_synth.getUnknownOpcodes();
            info.parseMessages = m_synth.getParseMessages();
            for (const auto& kl : m_synth.getKeyLabels()) info.keyLabels.emplace_back(int(kl.first), kl.second);
            if (ok && info.regions > 0)
            {
                info.status = Status::Ready;
                const auto summaries = m_synth.getRegionSummaries();
                info.keyMap = std::make_shared<KeyMap>(BuildKeyMap(summaries, info.keyLabels));
                auto program = std::make_shared<ProgramMap>();
                program->regions = summaries;
                program->blocks = m_synth.getSourceBlocks();
                for (const auto& b : program->blocks)
                    if (!b.file.empty() && std::find(program->files.begin(), program->files.end(), b.file) == program->files.end())
                        program->files.push_back(b.file);
                CountSampleFiles(info, summaries, fsPath.parent_path(), program->missingSamples);
                info.program = std::move(program);
            }
            else
            {
                info.status = Status::Failed;
                info.error = "No playable regions in this file";
            }
        }
    }

    // notes between zones: what to render, and whether the cache has them all already
    std::shared_ptr<NotePlan> plan;
    if (info.status == Status::Ready && info.program)
    {
        const NoteSettings settings = GetNoteSettings();
        std::vector<NoteJob> jobs = PlanNotes(*info.program, path, settings, NoteCacheDir());
        std::string content;
        if (!jobs.empty() && ReadFileText(U8(path), content))
        {
            plan = std::make_shared<NotePlan>();
            plan->path = path;
            plan->content = std::move(content);
            plan->settings = settings;
            plan->jobs = std::move(jobs);
            plan->state.reset(new std::atomic<uint8_t>[plan->jobs.size()]);
            int cached = 0;
            for (size_t i = 0; i < plan->jobs.size(); ++i)
            {
                std::error_code ec;
                const bool have = std::filesystem::is_regular_file(U8(plan->jobs[i].cacheFile), ec);
                plan->state[i].store(have ? 1 : 0, std::memory_order_relaxed);
                cached += have ? 1 : 0;
            }
            plan->done.store(cached, std::memory_order_relaxed);
            plan->tried.store(cached, std::memory_order_relaxed);
            std::vector<std::string> keep;
            for (const auto& j : plan->jobs) keep.push_back(j.cacheFile);
            PruneNoteCache(NoteCacheDir(), uint64_t(4) << 30, keep);
        }
    }

    {
        std::lock_guard<std::mutex> lk(m_infoMutex);
        if (m_requestedPath != path) return; // ignore results of superseded requests
        if (plan) plan->generation = ++m_generation;
        m_plan = plan;
        m_origins.reset();
        info.notes = plan;
        m_info = std::move(info);
    }
    if (!plan) return;
    if (plan->tried.load(std::memory_order_acquire) == int(plan->jobs.size()))
        DoNotes(plan->generation); // all in the cache: in at once
    else
        m_pool.Start(plan);
}

void SfzEngine::DoNotes(uint64_t generation)
{
    std::shared_ptr<NotePlan> plan;
    std::shared_ptr<const ProgramMap> program;
    {
        std::lock_guard<std::mutex> lk(m_infoMutex);
        if (!m_plan || m_plan->generation != generation || m_info.status != Status::Ready || m_info.path != m_plan->path) return;
        plan = m_plan;
        program = m_info.program;
    }
    // the notes that rendered, with their cache files as the samples
    std::vector<NoteJob> jobs;
    std::vector<std::string> values;
    for (size_t i = 0; i < plan->jobs.size(); ++i)
        if (plan->state[i].load(std::memory_order_acquire) == 1)
        {
            jobs.push_back(plan->jobs[i]);
            values.push_back(GenericU8(U8(plan->jobs[i].cacheFile)));
        }
    std::string error;
    std::vector<TextEdit> edits;
    std::string text = plan->content;
    bool ok = !jobs.empty() && NoteZoneEdits(*program, plan->path, plan->content, jobs, values, true, edits, error) && ApplyTextEdits(text, edits, error);
    std::shared_ptr<std::vector<NoteOrigin>> origins;
    if (ok)
    {
        std::lock_guard<std::mutex> render(m_renderMutex);
        ok = m_synth.loadSfzString(plan->path, text) && m_synth.getNumRegions() > 0;
        if (ok)
            origins = std::make_shared<std::vector<NoteOrigin>>(ReadNoteOrigins(*program, m_synth.getRegionSummaries(), m_synth.getSourceBlocks()));
        else
        {
            error = "The instrument did not load with the rendered notes";
            m_synth.loadSfzFile(plan->path); // back to the file as written
        }
        ++m_synthSerial;
        std::lock_guard<std::mutex> lk(m_infoMutex);
        m_origins = origins;
        m_originsSerial = m_synthSerial;
    }
    std::lock_guard<std::mutex> lk(m_infoMutex);
    if (!m_plan || m_plan->generation != generation) return;
    m_info.notesPlaying = ok;
    if (error.empty() && !ok)
    {
        std::lock_guard<std::mutex> el(plan->errorMutex);
        error = plan->firstError.empty() ? std::string("No note could be rendered") : plan->firstError;
    }
    m_info.notesError = ok ? std::string() : error;
}

} // namespace scp
