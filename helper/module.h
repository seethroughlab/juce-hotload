#pragma once
// Opening a plugin binary and finding its entry symbols, per platform. A module is opened once per helper process
// and never closed: the helper exits instead.
#include <string>

namespace hotload {

struct Module {
    void* handle = nullptr;    // CFBundleRef on macOS, HMODULE on Windows, dlopen handle elsewhere
    void* bundle_ref = nullptr;   // macOS only: the CFBundleRef a VST3's bundleEntry wants
    std::string binary;        // the file that was loaded
};

// `bundle` is a .vst3/.clap folder or a single file. The binary inside a folder is found the usual way:
// Contents/MacOS/<name> on macOS, Contents/<arch>-win/<name>.<ext> on Windows.
bool open_module(const std::string& bundle, Module* m, std::string* error);
void* find_symbol(const Module& m, const char* name);

}   // namespace hotload
