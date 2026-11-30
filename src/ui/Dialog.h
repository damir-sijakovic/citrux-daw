#pragma once
#include <RmlUi/Core/EventListener.h>
#include <functional>
#include <string>
#include <vector>

namespace Rml { class Element; class ElementDocument; }

namespace daw {

struct DialogButton {
    enum Kind { Normal, Danger, Cancel };
    std::string label;
    std::function<void()> action; // may be empty (just closes)
    Kind kind = Normal;
    bool isDefault = false;       // Enter
};

// Modal message box: a dimmed overlay with a title, a text and buttons. Enter runs the default
// button, Esc the Cancel one; while it is open, keys do not reach the rest of the program.
class DialogBox : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Ask(const std::string& title, const std::string& text, std::vector<DialogButton> buttons);
    // A number to type (OK / Cancel): ok gets it, clamped to lo..hi.
    void AskNumber(const std::string& title, const std::string& text, int value, int lo, int hi, std::function<void(int)> ok);
    bool IsOpen() const { return open_; }
    bool OnKey(bool enter, bool escape); // returns true: the key belongs to the dialog
    void ProcessEvent(Rml::Event& event) override;

private:
    void run(int index);

    Rml::ElementDocument* doc_ = nullptr;
    Rml::Element* modal_ = nullptr;
    std::vector<DialogButton> buttons_;
    bool open_ = false;
    int number_ = 0, lo_ = 0, hi_ = 0;
    bool hasNumber_ = false;
};

DialogBox& Dialog();

} // namespace daw
