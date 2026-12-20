#include "module.h"

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace hotload {

namespace fs = std::filesystem;

namespace {

fs::path from_utf8(const std::string& s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}
std::string to_utf8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

// The binary inside a bundle folder, or the path itself when it is a file.
fs::path binary_in(const fs::path& bundle) {
    std::error_code ec;
    if (!fs::is_directory(bundle, ec)) return bundle;
    const fs::path stem = bundle.stem();
#if defined(__APPLE__)
    return bundle / "Contents" / "MacOS" / stem;
#elif defined(_WIN32)
#if defined(_M_ARM64) || defined(__aarch64__)
    const char* archs[] = { "arm64-win", "arm64x-win", "arm64ec-win" };
#else
    const char* archs[] = { "x86_64-win" };
#endif
    for (const char* a : archs) {
        const fs::path p = bundle / "Contents" / a / bundle.filename();
        if (fs::exists(p, ec)) return p;
    }
    return bundle / "Contents" / archs[0] / bundle.filename();
#else
    // The VST3 bundle's folder for this machine: x86_64-linux, aarch64-linux, i386-linux, ...
#if defined(__aarch64__)
    const char* arch = "aarch64-linux";
#elif defined(__x86_64__)
    const char* arch = "x86_64-linux";
#elif defined(__i386__)
    const char* arch = "i386-linux";
#elif defined(__arm__)
    const char* arch = "armv7l-linux";
#else
    const char* arch = "x86_64-linux";
#endif
    return bundle / "Contents" / arch / (stem.string() + ".so");
#endif
}

}   // namespace

bool open_module(const std::string& bundle_utf8, Module* m, std::string* error) {
    const fs::path bundle = from_utf8(bundle_utf8);
    const fs::path bin = binary_in(bundle);
    m->binary = to_utf8(bin);
    std::error_code ec;
    if (!fs::exists(bin, ec)) {
        if (error) *error = "no binary at " + m->binary;
        return false;
    }
#if defined(__APPLE__)
    if (fs::is_directory(bundle, ec)) {
        // A bundle is loaded through CFBundle: a VST3's bundleEntry wants the CFBundleRef.
        CFURLRef url = CFURLCreateFromFileSystemRepresentation(
            kCFAllocatorDefault, reinterpret_cast<const UInt8*>(bundle_utf8.c_str()),
            static_cast<CFIndex>(bundle_utf8.size()), true);
        CFBundleRef b = url ? CFBundleCreate(kCFAllocatorDefault, url) : nullptr;
        if (url) CFRelease(url);
        if (!b) {
            if (error) *error = "not a bundle: " + bundle_utf8;
            return false;
        }
        CFErrorRef err = nullptr;
        if (!CFBundleLoadExecutableAndReturnError(b, &err)) {
            std::string why = "cannot load " + m->binary;
            if (err) {
                if (CFStringRef d = CFErrorCopyDescription(err)) {
                    char buf[1024];
                    if (CFStringGetCString(d, buf, sizeof buf, kCFStringEncodingUTF8)) why += ": " + std::string(buf);
                    CFRelease(d);
                }
                CFRelease(err);
            }
            CFRelease(b);
            if (error) *error = why;
            return false;
        }
        m->handle = b;
        m->bundle_ref = b;
        return true;
    }
    m->handle = dlopen(m->binary.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!m->handle) {
        if (error) *error = std::string("cannot load: ") + dlerror();
        return false;
    }
    return true;
#elif defined(_WIN32)
    HMODULE h = LoadLibraryW(bin.wstring().c_str());
    if (!h) {
        if (error) *error = "cannot load " + m->binary + " (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    m->handle = h;
    return true;
#else
    m->handle = dlopen(m->binary.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!m->handle) {
        if (error) *error = std::string("cannot load: ") + dlerror();
        return false;
    }
    return true;
#endif
}

void* find_symbol(const Module& m, const char* name) {
    if (!m.handle) return nullptr;
#if defined(__APPLE__)
    if (m.bundle_ref) {
        CFStringRef s = CFStringCreateWithCString(kCFAllocatorDefault, name, kCFStringEncodingUTF8);
        void* p = CFBundleGetFunctionPointerForName(static_cast<CFBundleRef>(m.bundle_ref), s);
        CFRelease(s);
        return p;
    }
    return dlsym(m.handle, name);
#elif defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(m.handle), name));
#else
    return dlsym(m.handle, name);
#endif
}

}   // namespace hotload
