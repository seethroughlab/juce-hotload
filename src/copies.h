#pragma once
// Each build is loaded from its own copy, never from the build folder: on Windows a loaded DLL is locked, so the
// next link (and JUCE's copy step) would fail, and on macOS a fresh path keeps the loader from reusing a cached
// bundle. Copies live in one folder per run of the app, and are removed once no helper uses them.
#include <filesystem>
#include <string>
#include <vector>

namespace hotload {

namespace fs = std::filesystem;

class BuildCopies {
public:
    // `root` holds this run's copies; empty picks <temp>/juce-hotload/<process id>.
    explicit BuildCopies(fs::path root = {});
    ~BuildCopies();   // removes this run's copies

    // Copies `bundle` (a folder or a single file) to a new numbered folder, keeping its name, and on macOS clears
    // the quarantine flag. Returns the copy's path, or empty with `error` set.
    fs::path copy(const fs::path& bundle, std::string* error);

    // Removes every copy except those in `keep` (the builds helpers still run).
    void prune(const std::vector<fs::path>& keep);

    const fs::path& root() const { return root_; }

private:
    fs::path root_;
    int next_ = 1;
};

}   // namespace hotload
