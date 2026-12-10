#include "sfz_engine.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <set>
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
} // namespace

SfzEngine::SfzEngine()
{
    m_thread = std::thread([this] { LoaderThread(); });
}

SfzEngine::~SfzEngine()
{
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

void SfzEngine::LoaderThread()
{
    std::unique_lock<std::mutex> lk(m_queueMutex);
    for (;;)
    {
        m_queueCv.wait(lk, [this] { return m_quit || m_hasRequest; });
        if (m_quit) break;
        const std::string path = m_pendingPath;
        m_hasRequest = false;
        lk.unlock();
        DoLoad(path);
        lk.lock();
        if (!m_hasRequest)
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

    if (path.empty())
    {
        std::lock_guard<std::mutex> render(m_renderMutex);
        m_synth.loadSfzString("empty.sfz", "");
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

    std::lock_guard<std::mutex> lk(m_infoMutex);
    if (m_requestedPath == path) m_info = std::move(info); // ignore results of superseded requests
}

} // namespace scp
