#include "local_scan.h"

#include <samplecloud/paths.h>

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace fs = std::filesystem;
namespace sc = samplecloud;

namespace scp
{

LocalScan::~LocalScan() { Stop(); }

void LocalScan::Stop()
{
    m_cancel = true;
    if (m_thread.joinable()) m_thread.join();
    m_cancel = false;
}

void LocalScan::Start(std::vector<std::string> roots)
{
    Stop();
    m_started = true;
    m_roots = roots;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_items.clear();
    }
    m_scanning = true;
    m_thread = std::thread([this, roots = std::move(roots)] {
        std::vector<Item> found;
        size_t seen = 0;
        for (const auto& rootUtf8 : roots)
        {
            const fs::path root = sc::PathFromUtf8(rootUtf8);
            std::error_code ec;
            fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
            for (; !ec && it != end && !m_cancel && seen < kMaxEntries; it.increment(ec))
            {
                ++seen;
                std::error_code fec;
                if (!it->is_regular_file(fec)) continue;
                std::string ext = it->path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
                if (ext != ".sfz") continue;
                Item item;
                item.path = sc::PathToUtf8(it->path());
                item.name = sc::PathToUtf8(it->path().stem());
                item.folder = sc::PathToUtf8(it->path().parent_path().lexically_relative(root));
                if (item.folder == ".") item.folder.clear();
                item.root = rootUtf8;
                found.push_back(std::move(item));
            }
            if (m_cancel) break;
        }
        std::sort(found.begin(), found.end(), [](const Item& a, const Item& b) { return a.path < b.path; });
        found.erase(std::unique(found.begin(), found.end(), [](const Item& a, const Item& b) { return a.path == b.path; }), found.end());
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_items = std::move(found);
        }
        m_scanning = false;
    });
}

size_t LocalScan::Count() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_items.size();
}

std::vector<LocalScan::Item> LocalScan::Items() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_items;
}

} // namespace scp
