#pragma once
// Notepad: a text area in the effect chain for your own notes (ideas, settings, lyrics, to-dos).
// The sound passes unchanged. The text is saved with the song and in effect presets (Effect::Data,
// with %XX escapes for the characters the song format uses: % : ; , and line breaks).
#include "audio/Effects.h"
#include <mutex>
#include <string>

namespace daw {

class NotepadFx : public Effect {
public:
    const char* TypeId() const override { return "notepad"; }
    const char* Name() const override { return "Notepad"; }
    const std::vector<ParamInfo>& Params() const override { static const std::vector<ParamInfo> none; return none; }
    void Prepare(int) override {}
    void Process(float*, int, const FxContext&) override {}
    std::string Status() const override;
    std::string Data() const override;
    void SetData(const std::string& s) override;

    // UI thread
    std::string Text() const { std::lock_guard<std::mutex> l(m_); return text_; }
    void SetText(const std::string& t) { std::lock_guard<std::mutex> l(m_); text_ = t; }

private:
    mutable std::mutex m_;
    std::string text_;
};

std::unique_ptr<Effect> MakeNotepadFx();

} // namespace daw
