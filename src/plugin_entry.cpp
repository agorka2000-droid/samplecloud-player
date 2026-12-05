// Plugin factory and the entry functions the clap-wrapper entry file (clap_entry.cpp) exports.

#include "plugin_entry.h"

#include "player_plugin.h"
#include "plugin_info.h"

#include <clapwrapper/vst3.h>

#include <cstring>

namespace
{
uint32_t FactoryCount(const clap_plugin_factory*) { return 1; }

const clap_plugin_descriptor* FactoryDescriptor(const clap_plugin_factory*, uint32_t index)
{
    return index == 0 ? scp::PlayerPlugin::Descriptor() : nullptr;
}

const clap_plugin* FactoryCreate(const clap_plugin_factory*, const clap_host* host, const char* pluginId)
{
    if (!clap_version_is_compatible(host->clap_version)) return nullptr;
    if (!pluginId || std::strcmp(pluginId, scp::PlayerPlugin::Descriptor()->id) != 0) return nullptr;
    return scp::PlayerPlugin::Create(host);
}

const clap_plugin_factory kFactory = {FactoryCount, FactoryDescriptor, FactoryCreate};

// VST3 factory info for clap-wrapper (otherwise it reports the contact e-mail as "info@").
clap_plugin_factory_as_vst3 MakeVst3Factory()
{
    clap_plugin_factory_as_vst3 f{};
    f.vendor = SCP_VENDOR;
    f.vendor_url = SCP_URL;
    f.email_contact = "";
    f.get_vst3_info = nullptr;
    return f;
}
const clap_plugin_factory_as_vst3 kVst3Factory = MakeVst3Factory();
} // namespace

bool scp_entry_init(const char* /*pluginPath*/) { return true; }

void scp_entry_deinit() {}

const void* scp_entry_get_factory(const char* factoryId)
{
    if (!std::strcmp(factoryId, CLAP_PLUGIN_FACTORY_ID)) return &kFactory;
    if (!std::strcmp(factoryId, CLAP_PLUGIN_FACTORY_INFO_VST3) || !std::strcmp(factoryId, CLAP_PLUGIN_FACTORY_INFO_VST3_V1)) return &kVst3Factory;
    return nullptr;
}
