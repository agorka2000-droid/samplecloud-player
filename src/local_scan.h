#pragma once
// Finds .sfz instruments under a set of folders on a worker thread (Browse > On disk).

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace scp
{

class LocalScan
{
public:
    struct Item
    {
        std::string path;   ///< UTF-8
        std::string name;   ///< file name without .sfz
        std::string folder; ///< the folder it is in, relative to the searched folder it was found under
        std::string root;   ///< that searched folder
    };

    ~LocalScan();
    /// Starts over with these folders (a scan in progress is cancelled).
    void Start(std::vector<std::string> roots);
    bool Started() const { return m_started; }
    bool Scanning() const { return m_scanning; }
    std::vector<Item> Items() const;
    size_t Count() const;
    const std::vector<std::string>& Roots() const { return m_roots; }

    /// Upper bound on files looked at per scan, so a whole drive cannot stall it.
    static constexpr size_t kMaxEntries = 400000;

private:
    void Stop();
    std::thread m_thread;
    std::atomic<bool> m_cancel{false};
    std::atomic<bool> m_scanning{false};
    bool m_started = false;
    std::vector<std::string> m_roots;
    mutable std::mutex m_mutex;
    std::vector<Item> m_items;
};

} // namespace scp
