// The exported clap_entry. clap-wrapper compiles this file once per format (CLAP, VST3,
// AUv2, standalone) and links it against chromawave_spike_impl (make_clapfirst_plugins).
#include <clap/clap.h>

bool cw_entry_init(const char* plugin_path);
void cw_entry_deinit();
const void* cw_entry_get_factory(const char* factory_id);

extern "C" {
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"
#endif
CLAP_EXPORT const clap_plugin_entry_t clap_entry = {CLAP_VERSION_INIT, cw_entry_init, cw_entry_deinit,
                                                    cw_entry_get_factory};
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
}
