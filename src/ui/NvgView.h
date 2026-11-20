#pragma once
// An RmlUi element whose content is drawn with nanovg.
//
// Each view renders into its own offscreen framebuffer (before RmlUi's frame starts),
// and RmlUi draws that texture as a quad. This keeps GL state of the two libraries
// apart and lets views live inside overlapping, clipped RmlUi windows.
#include "ui/Nvg.h"
#include <RmlUi/Core/CallbackTexture.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/Geometry.h>
#include <vector>

namespace daw {

class NvgView : public Rml::Element {
public:
    explicit NvgView(const Rml::String& tag);
    ~NvgView() override;

    // Called once per frame for every live view, before Rml::Context::Render().
    static void RenderAll(NVGcontext* vg, double dt);
    // Textures owned by views; the renderer must not delete these.
    static bool IsViewTexture(Rml::TextureHandle handle);

    void MarkDirty() { dirty_ = true; }

protected:
    // Draw the content in CSS pixels (0,0)-(w,h).
    virtual void Draw(NVGcontext* vg, float w, float h) = 0;
    // Per-frame hook for animation (call MarkDirty() when something changed).
    virtual void Tick(double dt) {}

    // Mouse position relative to the content box, in CSS pixels.
    Rml::Vector2f LocalMouse(const Rml::Event& e) const;
    Rml::Vector2f LocalPoint(float windowX, float windowY) const; // a window position, the same way
    Rml::Vector2f ContentSize() const;

    void OnRender() override;
    void OnResize() override;

private:
    void RenderOffscreen(NVGcontext* vg);
    void ReleaseTarget();

    NVGLUframebuffer* fb_ = nullptr;
    int fbW_ = 0, fbH_ = 0;
    float dpr_ = 1.f;
    bool dirty_ = true;
    int schemeSeen_ = -1; // the color scheme revision drawn
    bool textureDirty_ = true;
    bool geometryDirty_ = true;
    Rml::CallbackTexture texture_;
    Rml::Geometry geometry_;

    static std::vector<NvgView*>& Views();
};

} // namespace daw
