#pragma once
// The controls `play` opens: the chain, the notes going in, and the grooves, in a window of their own on macOS and in
// the browser elsewhere. A small web server on this computer only (127.0.0.1) feeds them; the page shows the state the main loop publishes and sends back the same commands one can type.
#include <functional>
#include <memory>
#include <string>

namespace hotload {

// Opens a web address or a folder in whatever the user opens them with.
void open_outside(const std::string& what);

class Panel {
public:
    Panel();
    ~Panel();
    // `command` gets a typed line, `note` a key pressed on the page, `plugins` answers with the installed plugins
    // (JSON), `midi_file` gets a MIDI file opened on the page (and the group shown there) and answers with what went wrong, or nothing. All are called on the server's threads. `port` 0 takes any free one.
    bool start(int port, std::function<void(std::string)> command, std::function<void(int key, float velocity)> note,
               std::function<std::string()> plugins,
               std::function<std::string(std::string name, std::string group, std::string bytes)> midi_file);
    void publish(std::string state);
    // The page's address, with the session's token after '#' (never sent to the server: the page reads it and sends
    // it back in X-Hotload on every request, as must anything else that talks to this).
    std::string url() const;
    const std::string& token() const;
    // Opens the controls, or brings them to the front. `window`: in their own window (juce-hotload-window, beside this
    // program), if there is one. Returns whether that is where they are; otherwise the browser has them.
    bool open(bool window);

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}   // namespace hotload
