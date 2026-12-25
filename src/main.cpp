// Citrux — a pattern-and-playlist DAW: channel rack, piano roll, playlist, mixer.
// GLFW window, RmlUi (chrome) + nanovg (keyboard, mixer), TinySoundFont + ALSA (audio, MIDI in).
//
//   citrux [main.sf2] [--screenshot out.png] [--frames N] [--size WxH] [--open channels,keyboard,mixer]
//           [--notes 60,64,67]   (debug: hold these notes on the selected channel)
//           [--play]             (start the transport)
//           [--channel N]        (select rack channel N, 1-based; 0 = master)
//           [--browser presets|files|samples]
//           [--no-remote]        (do not open the remote-control socket, see Remote.h)
#define GLFW_INCLUDE_NONE
#include "ui/Nvg.h"
#include "RmlUi_Platform_GLFW.h"
#include "RmlUi_Renderer_GL3.h"
#include "AppState.h"
#include "Remote.h"
#include "audio/Engine.h"
#include "audio/MidiIn.h"
#include "ui/AnalyzerView.h"
#include "ui/ScopeView.h"
#include "ui/StereoView.h"
#include "ui/BandsView.h"
#include "ui/GeqView.h"
#include "ui/SpectralView.h"
#include "ui/HexWaveView.h"
#include "ui/WavetableView.h"
#include "ui/BrowserPanel.h"
#include "ui/Dialog.h"
#include "ui/EffectsPanel.h"
#include "ui/InstrumentPanel.h"
#include "ui/QuantizePanel.h"
#include "ui/GroovePanel.h"
#include "ui/ClipsPanel.h"
#include "ui/SettingsPanel.h"
#include "ui/ColorScheme.h"
#include "ui/SampleView.h"
#include "ui/HarmonicsView.h"
#include "ui/Wt2BarsView.h"
#include "ui/Wt2StepsView.h"
#include "ui/DexedView.h"
#include "ui/SpectralCanvas.h"
#include "ui/SlicerView.h"
#include "ui/CurveGateView.h"
#include "ui/WaveShaperView.h"
#include "ui/ConvolutionView.h"
#include "ui/MultibandView.h"
#include "ui/NoteCircleView.h"
#include "ui/DrumCircleView.h"
#include "ui/RecorderView.h"
#include "ui/PlayerView.h"
#include "ui/StepSeqView.h"
#include "ui/LimiterView.h"
#include "ui/ScaleView.h"
#include "ui/PitchView.h"
#include "ui/VelocityView.h"
#include "ui/PatternView.h"
#include "ui/TrackerView.h"
#include "ui/DrumPadsView.h"
#include "ui/GlitchView.h"
#include "ui/StepsView.h"
#include "Locale.h"
#include "ui/AutomationView.h"
#include "ui/AutomationPanel.h"
#include "ui/IconView.h"
#include "ui/KeyboardView.h"
#include "ui/MixerView.h"
#include "ui/PianoRollView.h"
#include "ui/PlaylistView.h"
#include "ui/RackPanel.h"
#include "ui/Theme.h"
#include "ui/WindowManager.h"
#include <GLFW/glfw3.h>
#include "stb_image.h" // the implementation is in nanovg
#include <RmlUi/Core.h>
#include <RmlUi/Debugger.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace {

// Project root (holds assets/ and resources/): $DSDAW_ROOT, the executable's folder and
// its parents, the working directory, then the path the binary was built in.
std::string findRoot()
{
    namespace fs = std::filesystem;
    const auto ok = [](const fs::path& p) { std::error_code ec; return fs::exists(p / "assets/ui/main.rml", ec); };
    std::vector<fs::path> candidates;
    if (const char* env = std::getenv("DSDAW_ROOT")) candidates.emplace_back(env);
    std::error_code ec;
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec)
        for (fs::path p = exe.parent_path(); !p.empty() && p != p.root_path(); p = p.parent_path()) candidates.push_back(p);
    candidates.push_back(fs::current_path(ec));
    candidates.emplace_back(DSDAW_ROOT_DIR);
    for (const auto& c : candidates)
        if (ok(c)) return c.string();
    return DSDAW_ROOT_DIR;
}

// GL3 renderer that leaves textures owned by nanovg views alone, and loads PNG / JPG images too
// (stb_image, compiled into nanovg; the backend itself reads TGA only).
class UiRenderer : public RenderInterface_GL3 {
public:
    Rml::TextureHandle LoadTexture(Rml::Vector2i& dims, const Rml::String& source) override
    {
        std::string ext = std::filesystem::path(source).extension().string();
        for (char& c : ext) c = char(std::tolower((unsigned char)c)); // .JPG too
        if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".gif" && ext != ".bmp") return RenderInterface_GL3::LoadTexture(dims, source);
        int w = 0, h = 0, n = 0;
        unsigned char* px = stbi_load(source.c_str(), &w, &h, &n, 4);
        if (!px) return 0;
        for (int i = 0; i < w * h; ++i) { // RmlUi wants premultiplied alpha
            unsigned char* p = px + 4 * i;
            for (int c = 0; c < 3; ++c) p[c] = (unsigned char)((p[c] * p[3] + 127) / 255);
        }
        dims = {w, h};
        const Rml::TextureHandle t = GenerateTexture({px, size_t(w) * size_t(h) * 4}, dims);
        stbi_image_free(px);
        return t;
    }
    void ReleaseTexture(Rml::TextureHandle handle) override
    {
        if (daw::NvgView::IsViewTexture(handle)) return;
        RenderInterface_GL3::ReleaseTexture(handle);
    }
};

// GLFW system interface that prints RmlUi warnings and errors to stderr.
class UiSystem : public SystemInterface_GLFW {
public:
    using SystemInterface_GLFW::SystemInterface_GLFW;
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override
    {
        if (type != Rml::Log::LT_ALWAYS && type <= Rml::Log::LT_WARNING) std::fprintf(stderr, "rmlui: %s\n", message.c_str());
        return true;
    }
    // every text RmlUi builds (the layout, panels made at run time): into the language (Settings > Language)
    int TranslateString(Rml::String& translated, const Rml::String& input) override
    {
        translated = daw::Tr(input);
        return translated == input ? 0 : 1;
    }
};

struct App {
    GLFWwindow* window = nullptr;
    Rml::Context* context = nullptr;
    UiRenderer* renderer = nullptr;
    daw::WindowManager wm;
    daw::BrowserPanel browser;
    daw::RackPanel rack;
    daw::EffectsPanel effects;
    daw::InstrumentPanel instrument;
    daw::QuantizePanel quantize;
    daw::GroovePanel groove;
    daw::ClipsPanel clips;
    daw::SettingsPanel settings;
    daw::AutomationPanel automation;
    int glfwMods = 0;
    std::map<int, std::pair<int, int>> heldKeys; // glfw key -> (channel, note)
} app;

// The computer keyboard as notes (GLFW key codes are physical positions: Z is Y on QWERTZ).
// Default: tracker-style piano, two rows = two octaves from the base octave.
// Alternative (Settings > PC keys): semitones in order from Z, row by row up (full rows, Z to 0).
// Blues: the same keys, each one the next note of the C blues scale (C Eb F F# G Bb).
int noteForKey(int key)
{
    static const std::pair<int, int> piano[] = {
        {GLFW_KEY_Z, 0}, {GLFW_KEY_S, 1}, {GLFW_KEY_X, 2}, {GLFW_KEY_D, 3}, {GLFW_KEY_C, 4}, {GLFW_KEY_V, 5},
        {GLFW_KEY_G, 6}, {GLFW_KEY_B, 7}, {GLFW_KEY_H, 8}, {GLFW_KEY_N, 9}, {GLFW_KEY_J, 10}, {GLFW_KEY_M, 11},
        {GLFW_KEY_COMMA, 12}, {GLFW_KEY_L, 13}, {GLFW_KEY_PERIOD, 14}, {GLFW_KEY_SEMICOLON, 15}, {GLFW_KEY_SLASH, 16},
        {GLFW_KEY_Q, 12}, {GLFW_KEY_2, 13}, {GLFW_KEY_W, 14}, {GLFW_KEY_3, 15}, {GLFW_KEY_E, 16}, {GLFW_KEY_R, 17},
        {GLFW_KEY_5, 18}, {GLFW_KEY_T, 19}, {GLFW_KEY_6, 20}, {GLFW_KEY_Y, 21}, {GLFW_KEY_7, 22}, {GLFW_KEY_U, 23},
        {GLFW_KEY_I, 24}, {GLFW_KEY_9, 25}, {GLFW_KEY_O, 26}, {GLFW_KEY_0, 27}, {GLFW_KEY_P, 28},
    };
    static const int chromatic[] = { // 4 full rows of 10 keys: notes 0..39
        GLFW_KEY_Z, GLFW_KEY_X, GLFW_KEY_C, GLFW_KEY_V, GLFW_KEY_B, GLFW_KEY_N, GLFW_KEY_M, GLFW_KEY_COMMA, GLFW_KEY_PERIOD, GLFW_KEY_SLASH,
        GLFW_KEY_A, GLFW_KEY_S, GLFW_KEY_D, GLFW_KEY_F, GLFW_KEY_G, GLFW_KEY_H, GLFW_KEY_J, GLFW_KEY_K, GLFW_KEY_L, GLFW_KEY_SEMICOLON,
        GLFW_KEY_Q, GLFW_KEY_W, GLFW_KEY_E, GLFW_KEY_R, GLFW_KEY_T, GLFW_KEY_Y, GLFW_KEY_U, GLFW_KEY_I, GLFW_KEY_O, GLFW_KEY_P,
        GLFW_KEY_1, GLFW_KEY_2, GLFW_KEY_3, GLFW_KEY_4, GLFW_KEY_5, GLFW_KEY_6, GLFW_KEY_7, GLFW_KEY_8, GLFW_KEY_9, GLFW_KEY_0,
    };
    // Reverse (Settings > PC keys): the same range, the notes in reverse order (the top one on Z)
    const bool rev = daw::State().keyReverse;
    if (daw::State().keyLayout >= 1) {
        static const int blues[6] = {0, 3, 5, 6, 7, 10};
        const int n = int(std::size(chromatic));
        for (int i = 0; i < n; ++i)
            if (chromatic[i] == key) {
                const int j = rev ? n - 1 - i : i;
                return daw::State().keyLayout == 2 ? j / 6 * 12 + blues[j % 6] : j;
            }
        return -1;
    }
    for (const auto& [k, n] : piano)
        if (k == key) return rev ? 28 - n : n; // (the piano rows span notes 0 .. 28)
    return -1;
}

bool textFocused()
{
    Rml::Element* f = app.context ? app.context->GetFocusElement() : nullptr;
    return f && (f->GetTagName() == "input" || f->GetTagName() == "textarea");
}

// Returns true if the key was used as a note key.
bool handleNoteKey(int key, int action, int mods)
{
    if (action == GLFW_RELEASE) {
        auto it = app.heldKeys.find(key);
        if (it == app.heldKeys.end()) return false;
        daw::Audio().NoteOff(it->second.first, it->second.second);
        app.heldKeys.erase(it);
        return true;
    }
    if (mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER) || textFocused()) return false;
    const int off = noteForKey(key);
    if (off < 0) return false;
    if (action == GLFW_REPEAT || app.heldKeys.count(key)) return true;
    const daw::AppState& st = daw::State();
    const int note = (st.octave + 1) * 12 + off;
    if (note > 127) return true;
    const int ch = daw::KeyboardChannel(); // the selected channel, or the Keyboard window's pick
    app.heldKeys[key] = {ch, note};
    daw::Audio().NoteOn(ch, note, st.velocity);
    return true;
}

// F11: fullscreen on the monitor the window is on, and back to the window as it was.
void toggleFullscreen(GLFWwindow* w)
{
    static int wx = 100, wy = 100, ww = 1440, wh = 900; // the window before fullscreen
    if (GLFWmonitor* full = glfwGetWindowMonitor(w)) {
        (void)full;
        glfwSetWindowMonitor(w, nullptr, wx, wy, ww, wh, 0);
        return;
    }
    glfwGetWindowPos(w, &wx, &wy);
    glfwGetWindowSize(w, &ww, &wh);
    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    GLFWmonitor* best = glfwGetPrimaryMonitor();
    const int cx = wx + ww / 2, cy = wy + wh / 2;
    for (int i = 0; i < count; ++i) { // the monitor under the window's centre
        int mx, my;
        glfwGetMonitorPos(monitors[i], &mx, &my);
        const GLFWvidmode* m = glfwGetVideoMode(monitors[i]);
        if (m && cx >= mx && cx < mx + m->width && cy >= my && cy < my + m->height) best = monitors[i];
    }
    if (!best) return;
    const GLFWvidmode* mode = glfwGetVideoMode(best);
    if (mode) glfwSetWindowMonitor(w, best, 0, 0, mode->width, mode->height, mode->refreshRate);
}

void setupCallbacks(GLFWwindow* w)
{
    glfwSetKeyCallback(w, [](GLFWwindow* win, int key, int, int action, int mods) {
        app.glfwMods = mods;
        if (key == GLFW_KEY_F11 && action == GLFW_PRESS) { toggleFullscreen(win); return; }
        if (daw::Dialog().IsOpen()) { // a message box takes the keyboard: Enter / Esc, nothing plays
            const bool enter = key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER, esc = key == GLFW_KEY_ESCAPE;
            if (action == GLFW_PRESS && (enter || esc)) daw::Dialog().OnKey(enter, esc);
            else if (textFocused()) RmlGLFW::ProcessKeyCallback(app.context, key, action, mods); // its number field
            return;
        }
        if (daw::TrackerView::Editing() && (action == GLFW_PRESS || action == GLFW_REPEAT) && !textFocused()) { // a tracker takes the keys
            const int off = mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER) ? -1 : noteForKey(key);
            if (daw::TrackerView::EditKey(RmlGLFW::ConvertKey(key), RmlGLFW::ConvertKeyModifiers(mods), off)) return;
        }
        if (handleNoteKey(key, action, mods)) return;
        if (action == GLFW_PRESS || action == GLFW_REPEAT) {
            const Rml::Input::KeyIdentifier k = RmlGLFW::ConvertKey(key);
            if (k == Rml::Input::KI_F12 && action == GLFW_PRESS) { Rml::Debugger::SetVisible(!Rml::Debugger::IsVisible()); return; }
            if (app.wm.OnKey(k, RmlGLFW::ConvertKeyModifiers(mods))) return;
        }
        RmlGLFW::ProcessKeyCallback(app.context, key, action, mods);
    });
    glfwSetCharCallback(w, [](GLFWwindow*, unsigned int cp) {
        if (textFocused()) RmlGLFW::ProcessCharCallback(app.context, cp);
    });
    glfwSetCursorEnterCallback(w, [](GLFWwindow*, int entered) { RmlGLFW::ProcessCursorEnterCallback(app.context, entered); });
    glfwSetCursorPosCallback(w, [](GLFWwindow* win, double x, double y) {
        int ww = 1, wh = 1, fw = 1, fh = 1; // RmlUi's pixels (the framebuffer's), as its events give them
        glfwGetWindowSize(win, &ww, &wh);
        glfwGetFramebufferSize(win, &fw, &fh);
        daw::State().mouseX = float(x * fw / std::max(ww, 1));
        daw::State().mouseY = float(y * fh / std::max(wh, 1));
        RmlGLFW::ProcessCursorPosCallback(app.context, win, x, y, app.glfwMods);
    });
    glfwSetMouseButtonCallback(w, [](GLFWwindow*, int button, int action, int mods) {
        app.glfwMods = mods;
        RmlGLFW::ProcessMouseButtonCallback(app.context, button, action, mods);
    });
    glfwSetScrollCallback(w, [](GLFWwindow*, double, double y) { RmlGLFW::ProcessScrollCallback(app.context, y, app.glfwMods); });
    glfwSetFramebufferSizeCallback(w, [](GLFWwindow*, int width, int height) {
        app.renderer->SetViewport(width, height);
        RmlGLFW::ProcessFramebufferSizeCallback(app.context, width, height);
    });
    glfwSetDropCallback(w, [](GLFWwindow*, int count, const char** paths) {
        for (int i = 0; i < count; ++i) {
            std::string p = paths[i], ext = std::filesystem::path(p).extension().string();
            for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".sf2") { daw::State().pendingSf = p; break; }
            if (ext == ".wav" || ext == ".flac" || ext == ".ogg") { daw::UseChannel(daw::State().channel); daw::AssignSample(daw::State().channel, p); break; }
            if (ext == ".syx" && daw::Audio().IsDexed(daw::State().channel)) { // a DX7 .syx onto the selected FM channel
                daw::Dx7Bank bank;
                std::string err;
                if (daw::Dx7ReadSyx(p, bank, err)) { daw::State().dx7Loaded = p; break; }
            }
            if (ext == ".syx") { // a Squee program dump: onto the selected Squee channel, else a new one (other .syx: not here)
                std::vector<daw::SqueeProgram> progs;
                std::string err;
                if (!daw::ReadSqueeBank(p, progs, err)) { daw::State().notify(err); break; }
                int ch = daw::State().channel;
                if (!daw::Audio().IsSquee(ch)) ch = daw::AddInstrument(daw::Instrument::Squee);
                if (ch < 0) break;
                if (!daw::Audio().squee[ch].LoadProgram(p, 0, err)) daw::State().notify(err);
                else { daw::State().notify("LOADED " + daw::Audio().squee[ch].patchName); daw::State().touch(); }
                break;
            }
            if (ext == ".mid" || ext == ".midi") { // a MIDI file on a Player effect's view: its notes
                daw::PlayerView* pv = daw::PlayerViewAt(app.context ? app.context->GetHoverElement() : nullptr);
                if (!pv) { daw::State().notify("DROP MIDI FILES ON A PLAYER (EFFECTS WINDOW)"); break; }
                std::string err;
                if (!daw::LoadPlayerMidi(*pv->Target(), p, err)) daw::State().notify(err);
                else { daw::State().touch(); daw::State().notify("PLAYER: " + std::filesystem::path(p).stem().string()); }
                break;
            }
            if (ext == ".sy1") { // a One patch: onto the selected One channel, else a new One channel
                int ch = daw::State().channel;
                if (!daw::Audio().IsOne(ch)) ch = daw::AddInstrument(daw::Instrument::One);
                if (ch < 0) break; // (it said why: all channels in use)
                std::string err;
                if (!daw::Audio().one[ch].LoadSy1(p, err)) daw::State().notify(err);
                else { daw::State().notify("LOADED " + daw::Audio().one[ch].patchName); daw::State().touch(); }
                break;
            }
        }
    });
    glfwSetWindowCloseCallback(w, [](GLFWwindow* win) { // ask first ("save changes?")
        glfwSetWindowShouldClose(win, GLFW_FALSE);
        app.wm.AskQuit();
    });
    glfwSetWindowContentScaleCallback(w, [](GLFWwindow*, float xs, float) { RmlGLFW::ProcessContentScaleCallback(app.context, xs); });
}

bool saveScreenshot(const std::string& path, int w, int h)
{
    std::vector<unsigned char> px(size_t(w) * h * 4), flipped(px.size());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    for (int y = 0; y < h; ++y) std::memcpy(&flipped[size_t(y) * w * 4], &px[size_t(h - 1 - y) * w * 4], size_t(w) * 4);
    for (size_t i = 3; i < flipped.size(); i += 4) flipped[i] = 255;
    return stbi_write_png(path.c_str(), w, h, 4, flipped.data(), w * 4) != 0;
}

bool loadSoundFont(const std::string& path)
{
    // a dropped / chosen .sf2 becomes the selected channel's SoundFont (an empty rack gets a channel)
    daw::AppState& st = daw::State();
    if (!daw::ChannelUsed(st.channel)) daw::UseChannel(st.channel);
    const bool ok = daw::AssignSoundFont(st.channel, path);
    if (ok) std::printf("soundfont: channel %d <- %s (%zu presets)\n", st.channel + 1, path.c_str(), daw::Audio().Presets(st.channel).size());
    st.status.clear();
    return ok;
}

} // namespace

int main(int argc, char** argv)
{
    daw::AppState& st = daw::State();
    st.root = findRoot();
    daw::MakeUserFilesDir(); // ~/Documents/citrux-files and its folders, when missing

    bool autoPlay = false, remote = true;
    std::string screenshot, openList = "playlist,channels,pianoroll", sfArg, debugNotes, browserTab;
    int debugChannel = -1;
    int frames = 0, winW = 1440, winH = 900;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--screenshot" && i + 1 < argc) screenshot = argv[++i];
        else if (a == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
        else if (a == "--open" && i + 1 < argc) openList = argv[++i];
        else if (a == "--size" && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &winW, &winH);
        else if (a == "--notes" && i + 1 < argc) debugNotes = argv[++i];
        else if (a == "--play") autoPlay = true;
        else if (a == "--no-remote") remote = false;
        else if (a == "--channel" && i + 1 < argc) debugChannel = std::atoi(argv[++i]);
        else if (a == "--browser" && i + 1 < argc) browserTab = argv[++i];
        else if (a.rfind("--", 0) != 0) sfArg = a;
    }
    if (!screenshot.empty() && frames <= 0) frames = 30;

    // ---------------------------------------------------------------- audio
    daw::LoadSession();
    if (!daw::LoadLocale(st.language)) std::fprintf(stderr, "locale: no %s.json, English\n", st.language.c_str()); // before the layout is built
    daw::Audio().StartDevice();
    daw::Midi().Start();
    std::string sfPath = sfArg;
    if (sfPath.empty()) sfPath = daw::SessionSoundFont();
    if (sfPath.empty() || !std::filesystem::exists(sfPath)) sfPath = daw::FindSoundFont(st.root + "/resources/soundfonts/TimGM6mb.sf2");
    daw::Audio().SetDefaultSoundFont(sfPath); // what a new SoundFont channel starts with

    // ---------------------------------------------------------------- window
    glfwSetErrorCallback([](int code, const char* msg) { std::fprintf(stderr, "GLFW error %d: %s\n", code, msg); });
    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
    glfwWindowHint(GLFW_STENCIL_BITS, 8);
    if (!screenshot.empty()) glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

    app.window = glfwCreateWindow(winW, winH, "Citrux DAW", nullptr, nullptr);
    if (!app.window) { glfwTerminate(); return 1; }
    glfwMakeContextCurrent(app.window);
    glfwSwapInterval(1);
    glfwSetInputMode(app.window, GLFW_LOCK_KEY_MODS, GLFW_TRUE);

    Rml::String glMessage;
    if (!RmlGL3::Initialize(&glMessage)) { std::fprintf(stderr, "OpenGL init failed\n"); return 1; }
    std::printf("%s | %s\n", glMessage.c_str(), daw::Audio().AudioInfo().c_str());

    auto systemOwner = std::make_unique<UiSystem>(app.window);
    auto rendererOwner = std::make_unique<UiRenderer>();
    UiRenderer& renderer = *rendererOwner;
    if (!renderer) { std::fprintf(stderr, "RmlUi GL3 renderer failed\n"); return 1; }
    app.renderer = &renderer;

    int fbW, fbH;
    float dpr = 1.f;
    glfwGetFramebufferSize(app.window, &fbW, &fbH);
    glfwGetWindowContentScale(app.window, &dpr, nullptr);
    renderer.SetViewport(fbW, fbH);

    Rml::SetSystemInterface(systemOwner.get());
    Rml::SetRenderInterface(&renderer);
    Rml::Initialise();

    const std::string roboto = st.root + "/resources/fonts/Roboto/static/";
    Rml::LoadFontFace(roboto + "Roboto-Regular.ttf", true);
    Rml::LoadFontFace(roboto + "Roboto-Bold.ttf");
    // symbols Roboto lacks (▲ ▼ ▶ ▸ ▾ ...): from JetBrains Mono, a fallback (never chosen as the font)
    const std::string symbols = st.root + "/resources/fonts/JetBrainsMono-2.304/fonts/ttf/JetBrainsMono-Regular.ttf";
    Rml::LoadFontFace(symbols, true);

    Rml::ElementInstancerGeneric<daw::KeyboardView> keyboardInstancer;
    Rml::ElementInstancerGeneric<daw::MixerView> mixerInstancer;
    Rml::ElementInstancerGeneric<daw::IconView> iconInstancer;
    Rml::ElementInstancerGeneric<daw::AnalyzerView> analyzerInstancer;
    Rml::ElementInstancerGeneric<daw::ScopeView> scopeInstancer;
    Rml::ElementInstancerGeneric<daw::SampleView> sampleInstancer;
    Rml::ElementInstancerGeneric<daw::HarmonicsView> harmonicsInstancer;
    Rml::ElementInstancerGeneric<daw::Wt2BarsView> wt2BarsInstancer;
    Rml::ElementInstancerGeneric<daw::Wt2StepsView> wt2StepsInstancer;
    Rml::ElementInstancerGeneric<daw::DexedView> dexedViewInstancer;
    Rml::ElementInstancerGeneric<daw::SpectralCanvas> spectralCanvasInstancer;
    Rml::ElementInstancerGeneric<daw::SlicerView> slicerInstancer;
    Rml::ElementInstancerGeneric<daw::StereoView> stereoInstancer;
    Rml::ElementInstancerGeneric<daw::BandsView> bandsInstancer;
    Rml::ElementInstancerGeneric<daw::GeqView> geqInstancer;
    Rml::ElementInstancerGeneric<daw::CurveGateView> curveGateInstancer;
    Rml::ElementInstancerGeneric<daw::WaveShaperView> waveShaperInstancer;
    Rml::ElementInstancerGeneric<daw::ConvolutionView> convolutionInstancer;
    Rml::ElementInstancerGeneric<daw::MultibandView> multibandInstancer;
    Rml::ElementInstancerGeneric<daw::NoteCircleView> noteCircleInstancer;
    Rml::ElementInstancerGeneric<daw::DrumCircleView> drumCircleInstancer;
    Rml::ElementInstancerGeneric<daw::RecorderView> recorderInstancer;
    Rml::ElementInstancerGeneric<daw::PlayerView> playerInstancer;
    Rml::ElementInstancerGeneric<daw::StepSeqView> stepSeqInstancer;
    Rml::ElementInstancerGeneric<daw::LimiterView> limiterInstancer;
    Rml::ElementInstancerGeneric<daw::ScaleView> scaleInstancer;
    Rml::ElementInstancerGeneric<daw::PitchView> pitchInstancer;
    Rml::ElementInstancerGeneric<daw::VelocityView> velocityInstancer;
    Rml::ElementInstancerGeneric<daw::PatternView> patternInstancer;
    Rml::ElementInstancerGeneric<daw::TrackerView> trackerInstancer;
    Rml::ElementInstancerGeneric<daw::DrumPadsView> drumPadsInstancer;
    Rml::ElementInstancerGeneric<daw::GlitchView> glitchInstancer;
    Rml::ElementInstancerGeneric<daw::StepsView> stepsInstancer;
    Rml::ElementInstancerGeneric<daw::AutomationView> automationInstancer;
    Rml::ElementInstancerGeneric<daw::SpectralView> spectralInstancer;
    Rml::ElementInstancerGeneric<daw::HexWaveView> hexWaveInstancer;
    Rml::ElementInstancerGeneric<daw::WavetableView> wavetableInstancer;
    Rml::ElementInstancerGeneric<daw::PlaylistView> playlistInstancer;
    Rml::ElementInstancerGeneric<daw::PianoRollView> pianoRollInstancer;
    Rml::Factory::RegisterElementInstancer("playlist", &playlistInstancer);
    Rml::Factory::RegisterElementInstancer("pianoroll", &pianoRollInstancer);
    Rml::Factory::RegisterElementInstancer("keyboard", &keyboardInstancer);
    Rml::Factory::RegisterElementInstancer("mixer", &mixerInstancer);
    Rml::Factory::RegisterElementInstancer("icon", &iconInstancer);
    Rml::Factory::RegisterElementInstancer("fxanalyzer", &analyzerInstancer);
    Rml::Factory::RegisterElementInstancer("fxscope", &scopeInstancer);
    Rml::Factory::RegisterElementInstancer("samplewave", &sampleInstancer);
    Rml::Factory::RegisterElementInstancer("harmonics", &harmonicsInstancer);
    Rml::Factory::RegisterElementInstancer("dexedview", &dexedViewInstancer);
    Rml::Factory::RegisterElementInstancer("spectralcanvas", &spectralCanvasInstancer);
    Rml::Factory::RegisterElementInstancer("slicerview", &slicerInstancer);
    Rml::Factory::RegisterElementInstancer("fxstereo", &stereoInstancer);
    Rml::Factory::RegisterElementInstancer("fxbands", &bandsInstancer);
    Rml::Factory::RegisterElementInstancer("fxgeq", &geqInstancer);
    Rml::Factory::RegisterElementInstancer("fxcurvegate", &curveGateInstancer);
    Rml::Factory::RegisterElementInstancer("fxwaveshaper", &waveShaperInstancer);
    Rml::Factory::RegisterElementInstancer("fxconvolution", &convolutionInstancer);
    Rml::Factory::RegisterElementInstancer("fxmultiband", &multibandInstancer);
    Rml::Factory::RegisterElementInstancer("fxnotecircle", &noteCircleInstancer);
    Rml::Factory::RegisterElementInstancer("fxdrumcircle", &drumCircleInstancer);
    Rml::Factory::RegisterElementInstancer("fxrecorder", &recorderInstancer);
    Rml::Factory::RegisterElementInstancer("fxplayer", &playerInstancer);
    Rml::Factory::RegisterElementInstancer("fxstepseq", &stepSeqInstancer);
    Rml::Factory::RegisterElementInstancer("fxlimiter", &limiterInstancer);
    Rml::Factory::RegisterElementInstancer("fxscale", &scaleInstancer);
    Rml::Factory::RegisterElementInstancer("fxpitch", &pitchInstancer);
    Rml::Factory::RegisterElementInstancer("fxvelocity", &velocityInstancer);
    Rml::Factory::RegisterElementInstancer("fxpattern", &patternInstancer);
    Rml::Factory::RegisterElementInstancer("fxtracker", &trackerInstancer);
    Rml::Factory::RegisterElementInstancer("drumpads", &drumPadsInstancer);
    Rml::Factory::RegisterElementInstancer("fxglitch", &glitchInstancer);
    Rml::Factory::RegisterElementInstancer("fxsteps", &stepsInstancer);
    Rml::Factory::RegisterElementInstancer("automationview", &automationInstancer);
    Rml::Factory::RegisterElementInstancer("fxspectral", &spectralInstancer);
    Rml::Factory::RegisterElementInstancer("hexwaveview", &hexWaveInstancer);
    Rml::Factory::RegisterElementInstancer("wavetableview", &wavetableInstancer);
    Rml::Factory::RegisterElementInstancer("wt2bars", &wt2BarsInstancer);
    Rml::Factory::RegisterElementInstancer("wt2steps", &wt2StepsInstancer);

    app.context = Rml::CreateContext("main", Rml::Vector2i(fbW, fbH));
    st.screenScale = dpr;
    app.context->SetDensityIndependentPixelRatio(dpr * st.uiScale); // Settings: Interface scale
    Rml::Debugger::Initialise(app.context);

    NVGcontext* vg = nvgCreateGL3(NVG_ANTIALIAS | NVG_STENCIL_STROKES);
    if (!vg) { std::fprintf(stderr, "nanovg init failed\n"); return 1; }
    nvgCreateFont(vg, daw::theme::kLabelFont, (roboto + "Roboto-Bold.ttf").c_str());
    nvgCreateFont(vg, daw::theme::kMonoFont, (roboto + "Roboto-Regular.ttf").c_str());
    if (nvgCreateFont(vg, "symbols", symbols.c_str()) >= 0) { // (the same fallback for the drawn views)
        nvgAddFallbackFont(vg, daw::theme::kLabelFont, "symbols");
        nvgAddFallbackFont(vg, daw::theme::kMonoFont, "symbols");
    }

    Rml::ElementDocument* doc = app.context->LoadDocument(st.root + "/assets/ui/main.rml");
    if (doc) daw::ApplyColorScheme(doc, st.root); // Settings > Colors
    daw::ApplyBackdrop(doc); // Settings > Backdrop
    if (!doc) { std::fprintf(stderr, "failed to load main.rml\n"); return 1; }
    doc->Show();
    app.wm.Attach(doc);
    app.browser.Attach(doc);
    app.rack.Attach(doc);
    app.effects.Attach(doc);
    app.instrument.Attach(doc);
    app.quantize.Attach(doc);
    app.groove.Attach(doc);
    app.clips.Attach(doc);
    app.settings.Attach(doc);
    app.automation.Attach(doc);
    daw::Dialog().Attach(doc);
    setupCallbacks(app.window);


    app.context->Update();
    std::stringstream ss(openList);
    for (std::string id; std::getline(ss, id, ',');)
        if (!id.empty()) app.wm.ShowWindow(id, true);

    if (debugChannel == 0) st.selectMaster();
    else if (debugChannel > 0) st.selectChannel(debugChannel - 1);
    if (!browserTab.empty()) app.browser.SetTab(browserTab);
    if (!debugNotes.empty()) {
        std::stringstream ns(debugNotes);
        for (std::string n; std::getline(ns, n, ',');) daw::Audio().NoteOn(st.channel, std::atoi(n.c_str()), st.velocity);
    }

    if (autoPlay) daw::Audio().Play();
    daw::MarkSaved(); // what was loaded at start counts as saved
    if (remote) daw::Remote().Start();

    std::string loadingSf; // two-step load so "LOADING" is drawn before the blocking load
    std::string shownSongFile = "\x01";  // window title follows the song file
    double last = glfwGetTime();
    for (int frame = 0; !glfwWindowShouldClose(app.window); ++frame) {
        glfwPollEvents();
        const double now = glfwGetTime(), dt = now - last;
        last = now;

        if (!loadingSf.empty()) { loadSoundFont(loadingSf); loadingSf.clear(); }
        else if (!st.pendingSf.empty()) {
            loadingSf = st.pendingSf;
            st.pendingSf.clear();
            st.status = "LOADING " + std::filesystem::path(loadingSf).filename().string() + "...";
        }

        daw::Remote().Poll();
        if (st.quit) glfwSetWindowShouldClose(app.window, GLFW_TRUE);
        if (st.songFile != shownSongFile) {
            shownSongFile = st.songFile;
            const std::string name = st.songFile.empty() ? "untitled" : std::filesystem::path(st.songFile).stem().string();
            glfwSetWindowTitle(app.window, ("Citrux DAW - " + name).c_str());
        }
        app.wm.Update(dt);
        app.rack.Update(dt);
        app.effects.Update();
        app.instrument.Update();
        app.quantize.Update();
        app.groove.Update();
        app.clips.Update();
        app.settings.Update();
        app.automation.Update();
        app.browser.Update();
        app.context->Update();
        daw::NvgView::RenderAll(vg, dt);

        renderer.Clear();
        renderer.BeginFrame();
        app.context->Render();
        renderer.EndFrame();

        if (!screenshot.empty() && frame + 1 >= frames) {
            glfwGetFramebufferSize(app.window, &fbW, &fbH);
            const bool ok = saveScreenshot(screenshot, fbW, fbH);
            std::printf("screenshot %s: %s\n", ok ? "saved" : "FAILED", screenshot.c_str());
            break;
        }
        glfwSwapBuffers(app.window);
    }

    daw::Remote().Stop();
    if (screenshot.empty()) daw::SaveSession();
    daw::Midi().Stop();
    daw::Audio().StopDevice();

    doc->Close();
    Rml::Shutdown();
    nvgDeleteGL3(vg);
    rendererOwner.reset();
    RmlGL3::Shutdown();
    systemOwner.reset();
    glfwDestroyWindow(app.window);
    glfwTerminate();
    return 0;
}
