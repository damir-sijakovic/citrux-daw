#include "ui/Dialog.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <algorithm>
#include <cstdlib>

namespace daw {

namespace {
std::string esc(const std::string& s)
{
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '\n') o += "<br/>";
        else o += c;
    }
    return o;
}
} // namespace

DialogBox& Dialog()
{
    static DialogBox d;
    return d;
}

void DialogBox::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    modal_ = doc->GetElementById("modal");
    if (modal_) modal_->AddEventListener(Rml::EventId::Click, this);
}

void DialogBox::Ask(const std::string& title, const std::string& text, std::vector<DialogButton> buttons)
{
    if (!modal_) return;
    hasNumber_ = false;
    buttons_ = std::move(buttons);
    if (Rml::Element* e = doc_->GetElementById("mb-title")) e->SetInnerRML(esc(title));
    if (Rml::Element* e = doc_->GetElementById("mb-text")) e->SetInnerRML(esc(text));
    std::string rml;
    for (size_t i = 0; i < buttons_.size(); ++i) {
        const DialogButton& b = buttons_[i];
        std::string cls = "btn mbtn";
        if (b.kind == DialogButton::Danger) cls += " danger";
        if (b.isDefault) cls += " default";
        rml += "<div class=\"" + cls + "\" mb=\"" + std::to_string(i) + "\">" + esc(b.label) + "</div>";
    }
    if (Rml::Element* e = doc_->GetElementById("mb-btns")) e->SetInnerRML(rml);
    modal_->SetClass("open", true);
    open_ = true;
}

void DialogBox::AskNumber(const std::string& title, const std::string& text, int value, int lo, int hi, std::function<void(int)> ok)
{
    Ask(title, text, {{"OK", [this, ok] { if (ok) ok(number_); }, DialogButton::Normal, true}, {"Cancel", nullptr, DialogButton::Cancel}});
    if (!modal_) return;
    hasNumber_ = true;
    lo_ = lo;
    hi_ = hi;
    number_ = std::clamp(value, lo, hi);
    if (Rml::Element* e = doc_->GetElementById("mb-text")) {
        e->SetInnerRML(esc(text) + "<br/><input type=\"text\" id=\"mb-input\" class=\"mbinput\" maxlength=\"6\" value=\"" + std::to_string(number_) + "\"/>");
        if (Rml::Element* in = doc_->GetElementById("mb-input")) in->Focus();
    }
}

void DialogBox::run(int index)
{
    if (!open_ || index < 0 || index >= int(buttons_.size())) return;
    if (hasNumber_) // the typed number, before the box goes
        if (Rml::Element* in = doc_->GetElementById("mb-input")) {
            const std::string v = in->GetAttribute<Rml::String>("value", "");
            char* endp = nullptr;
            const long n = std::strtol(v.c_str(), &endp, 10);
            if (endp != v.c_str()) number_ = std::clamp(int(n), lo_, hi_);
            in->Blur();
        }
    std::function<void()> action = buttons_[size_t(index)].action;
    open_ = false;
    modal_->SetClass("open", false);
    buttons_.clear();
    if (action) action(); // after closing: the action may open another dialog
}

bool DialogBox::OnKey(bool enter, bool escape)
{
    if (!open_) return false;
    for (size_t i = 0; i < buttons_.size(); ++i) {
        if (enter && buttons_[i].isDefault) { run(int(i)); break; }
        if (escape && buttons_[i].kind == DialogButton::Cancel) { run(int(i)); break; }
    }
    return true;
}

void DialogBox::ProcessEvent(Rml::Event& e)
{
    Rml::Element* t = e.GetTargetElement();
    while (t && t != modal_ && !t->HasAttribute("mb")) t = t->GetParentNode();
    if (t && t != modal_) run(t->GetAttribute<int>("mb", -1));
    e.StopPropagation(); // clicks on the overlay do not reach the windows below
}

} // namespace daw
