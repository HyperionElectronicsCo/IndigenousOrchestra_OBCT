// Single source of truth for everything user-visible that carries the product name.
// Used by the VST3 factory (what hosts list/show) and by the panel renderer (top-right logo).
#pragma once

#define OBCT_PLUGIN_NAME  "Indigenous Orchestra's - OBCT"   // class name hosts display
#define OBCT_VENDOR_NAME  "Indigenous Orchestra's"          // vendor/company field in the factory
#define OBCT_PRODUCT_TAG  "OBCT"
#define OBCT_VERSION_STR  "1.0.0"

namespace obct {
inline constexpr const char* kPluginName = OBCT_PLUGIN_NAME;
inline constexpr const char* kVendorName = OBCT_VENDOR_NAME;
inline constexpr const char* kProductTag = OBCT_PRODUCT_TAG;
}  // namespace obct
