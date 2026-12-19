#pragma once
// Finding an installed effect by name, for `add` in a play session: the VST3 and CLAP bundles in the standard
// plugin folders, matched by a case-insensitive part of the bundle's file name.
//
//   macOS     /Library/Audio/Plug-Ins/{VST3,CLAP}, ~/Library/Audio/Plug-Ins/{VST3,CLAP}
//   Windows   %CommonProgramFiles%\{VST3,CLAP}, %LOCALAPPDATA%\Programs\Common\{VST3,CLAP}
//   others    ~/.vst3, ~/.clap, /usr/lib/vst3, /usr/lib/clap
//
// $JUCE_HOTLOAD_PLUGIN_PATH (folders separated by ':', or ';' on Windows) replaces these folders (tests use it).
// Folders are searched a few levels down (vendor folders), never inside a bundle.
#include <filesystem>
#include <string>
#include <vector>

namespace hotload {

namespace fs = std::filesystem;

// The folders searched, in order.
std::vector<fs::path> plugin_folders();

// The bundles in plugin_folders() whose file name contains `query` (case-insensitive). A name that is the
// query exactly (with or without its extension) wins over those that only contain it, and when every match has
// the same name, the VST3 wins over the CLAP. Several left: all of them, for the caller to list. An absolute
// path is taken as it is, if it exists.
std::vector<fs::path> find_installed(const std::string& query);

// Every bundle in plugin_folders(), by name.
std::vector<fs::path> list_installed();

}   // namespace hotload
