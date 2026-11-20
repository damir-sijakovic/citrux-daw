#include "ui/NvgView.h"
#include "ui/ColorScheme.h"
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/MeshUtilities.h>
#include <RmlUi/Core/RenderManager.h>
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace daw {

static std::unordered_set<uintptr_t>& viewTextures()
{
    static std::unordered_set<uintptr_t> s;
    return s;
}

std::vector<NvgView*>& NvgView::Views()
{
    static std::vector<NvgView*> v;
    return v;
}

bool NvgView::IsViewTexture(Rml::TextureHandle handle)
{
    return viewTextures().count(uintptr_t(handle)) != 0;
}

NvgView::NvgView(const Rml::String& tag) : Rml::Element(tag)
{
    Views().push_back(this);
}

NvgView::~NvgView()
{
    auto& v = Views();
    v.erase(std::remove(v.begin(), v.end(), this), v.end());
    ReleaseTarget();
}

void NvgView::ReleaseTarget()
{
    texture_ = Rml::CallbackTexture(); // RmlUi calls ReleaseTexture now; renderer skips view textures
    if (fb_) {
        viewTextures().erase(uintptr_t(fb_->texture));
        nvgluDeleteFramebuffer(fb_);
        fb_ = nullptr;
    }
    fbW_ = fbH_ = 0;
    textureDirty_ = true;
}

Rml::Vector2f NvgView::ContentSize() const
{
    return const_cast<NvgView*>(this)->GetBox().GetSize(Rml::BoxArea::Content) / dpr_;
}

Rml::Vector2f NvgView::LocalMouse(const Rml::Event& e) const
{
    const Rml::Vector2f m(e.GetParameter<float>("mouse_x", 0.f), e.GetParameter<float>("mouse_y", 0.f));
    // GetAbsoluteOffset is const-incorrect in RmlUi; it only reads layout.
    const Rml::Vector2f o = const_cast<NvgView*>(this)->GetAbsoluteOffset(Rml::BoxArea::Content);
    return (m - o) / dpr_;
}

Rml::Vector2f NvgView::LocalPoint(float windowX, float windowY) const
{
    const Rml::Vector2f o = const_cast<NvgView*>(this)->GetAbsoluteOffset(Rml::BoxArea::Content);
    return (Rml::Vector2f(windowX, windowY) - o) / dpr_;
}

void NvgView::OnResize()
{
    Rml::Element::OnResize();
    geometryDirty_ = true;
    dirty_ = true;
}

void NvgView::RenderAll(NVGcontext* vg, double dt)
{
    // Copy: drawing must not be affected by views created/destroyed meanwhile.
    std::vector<NvgView*> views = Views();
    for (NvgView* v : views) {
        if (!v->GetOwnerDocument() || !v->GetOwnerDocument()->IsVisible() || !v->IsVisible(true)) continue;
        v->Tick(dt);
        v->RenderOffscreen(vg);
    }
}

void NvgView::RenderOffscreen(NVGcontext* vg)
{
    if (Rml::Context* ctx = GetContext()) dpr_ = ctx->GetDensityIndependentPixelRatio();
    const Rml::Vector2f size = GetBox().GetSize(Rml::BoxArea::Content);
    const int w = int(std::lround(size.x)), h = int(std::lround(size.y));
    if (w <= 0 || h <= 0) return;

    if (!fb_ || w != fbW_ || h != fbH_) {
        ReleaseTarget();
        fb_ = nvgluCreateFramebuffer(vg, w, h, 0);
        if (!fb_) return;
        fbW_ = w; fbH_ = h;
        viewTextures().insert(uintptr_t(fb_->texture));
        textureDirty_ = geometryDirty_ = dirty_ = true;
    }
    if (schemeSeen_ != ColorSchemeRevision()) { schemeSeen_ = ColorSchemeRevision(); dirty_ = true; } // new colors
    if (!dirty_) return;
    dirty_ = false;

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fb_->fbo);
    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 0);
    glClearStencil(0);
    glStencilMask(0xff);
    glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    nvgBeginFrame(vg, w / dpr_, h / dpr_, dpr_);
    Draw(vg, w / dpr_, h / dpr_);
    nvgEndFrame(vg);

    glBindFramebuffer(GL_FRAMEBUFFER, GLuint(prevFbo));
}

void NvgView::OnRender()
{
    if (!fb_) return;
    Rml::RenderManager* rm = GetRenderManager();
    if (!rm) return;

    if (textureDirty_) {
        const GLuint tex = fb_->texture;
        const Rml::Vector2i dims(fbW_, fbH_);
        texture_ = rm->MakeCallbackTexture([tex, dims](const Rml::CallbackTextureInterface& ti) {
            ti.SetTextureHandle(Rml::TextureHandle(tex), dims);
            return true;
        });
        textureDirty_ = false;
        geometryDirty_ = true;
    }
    if (geometryDirty_) {
        Rml::Mesh mesh;
        const Rml::Vector2f size = GetBox().GetSize(Rml::BoxArea::Content);
        // FBO textures are bottom-up: flip V.
        Rml::MeshUtilities::GenerateQuad(mesh, Rml::Vector2f(0, 0), size, Rml::ColourbPremultiplied(255, 255, 255, 255),
                                         Rml::Vector2f(0, 1), Rml::Vector2f(1, 0));
        geometry_ = rm->MakeGeometry(std::move(mesh));
        geometryDirty_ = false;
    }
    geometry_.Render(GetAbsoluteOffset(Rml::BoxArea::Content), texture_);
}

} // namespace daw
