#include "gfx/gx_renderer.hpp"
#include "core/input.hpp"
#include "core/save.hpp"
#include "gfx/pocket_watch_icon.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <gccore.h>
#include <malloc.h>
#include <ogc/conf.h>
#include <sstream>
#include <vector>

GxRenderer g_gfx;

namespace {

constexpr int DEFAULT_FIFO_SIZE = 512 * 1024;
constexpr float PI_F = 3.14159265f;

const char FONT_CHARS[] =
    "0123456789 !\"#$%&'()*+,-./:;<=>?@"
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`"
    "abcdefghijklmnopqrstuvwxyz{|}~";

int glyphIndex(char ch) {
    for (int i = 0; FONT_CHARS[i] != '\0'; ++i) {
        if (FONT_CHARS[i] == ch) return i;
    }
    return 10; // space
}

void lzssDecompress(const uint8_t* src, uint32_t srcSize, uint8_t* dst, uint32_t dstSize) {
    uint32_t si = 0, di = 0;
    while (si < srcSize && di < dstSize) {
        uint8_t flags = src[si++];
        for (int bit = 0; bit < 8 && si < srcSize && di < dstSize; ++bit) {
            if (flags & (1 << bit)) {
                dst[di++] = src[si++];
            } else {
                if (si + 1 >= srcSize) break;
                uint16_t code = (static_cast<uint16_t>(src[si]) << 8) | src[si + 1];
                si += 2;
                uint32_t dist = (code >> 4) + 1;
                uint32_t len = (code & 0x0F) + 3;
                for (uint32_t k = 0; k < len && di < dstSize; ++k) {
                    dst[di] = dst[di - dist];
                    ++di;
                }
            }
        }
    }
}

inline void splitRgb(uint32_t rgb, float alpha, u8& r, u8& g, u8& b, u8& a) {
    r = static_cast<u8>((rgb >> 16) & 0xFF);
    g = static_cast<u8>((rgb >> 8) & 0xFF);
    b = static_cast<u8>(rgb & 0xFF);
    int ia = static_cast<int>(alpha * 255.0f + 0.5f);
    if (ia < 0) ia = 0;
    if (ia > 255) ia = 255;
    a = static_cast<u8>(ia);
}

std::vector<std::string> wrapTextLines(const std::string& text, float size, float maxWidth) {
    const float charAdv = 6.0f * (size / 8.0f);
    std::vector<std::string> lines;

    size_t start = 0;
    while (start <= text.size()) {
        size_t nl = text.find('\n', start);
        std::string para = (nl == std::string::npos) ? text.substr(start) : text.substr(start, nl - start);

        if (maxWidth <= 0.0f || para.empty()) {
            lines.push_back(para);
        } else {
            std::istringstream iss(para);
            std::string word;
            std::string cur;
            while (iss >> word) {
                std::string cand = cur.empty() ? word : (cur + " " + word);
                if (static_cast<float>(cand.size()) * charAdv <= maxWidth || cur.empty()) {
                    cur = cand;
                } else {
                    lines.push_back(cur);
                    cur = word;
                }
            }
            lines.push_back(cur);
        }

        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return lines;
}

} // namespace

void GxRenderer::init() {
    VIDEO_Init();
    rmode_ = VIDEO_GetPreferredMode(nullptr);

    frameBuffer_[0] = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rmode_));
    frameBuffer_[1] = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rmode_));

    VIDEO_Configure(rmode_);
    VIDEO_SetNextFramebuffer(frameBuffer_[0]);
    VIDEO_SetBlack(false);
    VIDEO_Flush();
    VIDEO_WaitVSync();
    if (rmode_->viTVMode & VI_NON_INTERLACE) VIDEO_WaitVSync();
    fb_ = 1;

    gpFifo_ = memalign(32, DEFAULT_FIFO_SIZE);
    std::memset(gpFifo_, 0, DEFAULT_FIFO_SIZE);
    GX_Init(gpFifo_, DEFAULT_FIFO_SIZE);

    GXColor bg = { 11, 9, 23, 255 };
    GX_SetCopyClear(bg, 0x00ffffff);
    GX_SetViewport(0, 0, rmode_->fbWidth, rmode_->efbHeight, 0, 1);
    f32 yscale = GX_GetYScaleFactor(rmode_->efbHeight, rmode_->xfbHeight);
    u32 xfbHeight = GX_SetDispCopyYScale(yscale);
    GX_SetScissor(0, 0, rmode_->fbWidth, rmode_->efbHeight);
    GX_SetDispCopySrc(0, 0, rmode_->fbWidth, rmode_->efbHeight);
    GX_SetDispCopyDst(rmode_->fbWidth, xfbHeight);
    GX_SetCopyFilter(rmode_->aa, rmode_->sample_pattern, GX_TRUE, rmode_->vfilter);
    GX_SetFieldMode(rmode_->field_rendering, (rmode_->viHeight == 2 * rmode_->xfbHeight) ? GX_ENABLE : GX_DISABLE);

    if (rmode_->aa) GX_SetPixelFmt(GX_PF_RGB565_Z16, GX_ZC_LINEAR);
    else GX_SetPixelFmt(GX_PF_RGB8_Z24, GX_ZC_LINEAR);

    GX_SetCullMode(GX_CULL_NONE);
    GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
    GX_SetAlphaUpdate(GX_TRUE);
    GX_SetColorUpdate(GX_TRUE);
    GX_CopyDisp(frameBuffer_[fb_], GX_TRUE);
    GX_SetDispCopyGamma(GX_GM_1_0);

    // VTXFMT0: textured + colored quads
    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XY, GX_F32, 0);
    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);

    // VTXFMT1: solid colored primitives
    GX_SetVtxAttrFmt(GX_VTXFMT1, GX_VA_POS, GX_POS_XY, GX_F32, 0);
    GX_SetVtxAttrFmt(GX_VTXFMT1, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);

    // Decompress texture atlas (GX_TF_RGBA8) and splash (GX_TF_RGB565) with 32-byte alignment
    atlasRaw_ = static_cast<uint8_t*>(memalign(32, Assets::ATLAS_RAW_SIZE));
    lzssDecompress(g_atlas_lzss, g_atlas_lzss_size, atlasRaw_, Assets::ATLAS_RAW_SIZE);
    DCFlushRange(atlasRaw_, Assets::ATLAS_RAW_SIZE);

    splashRaw_ = static_cast<uint8_t*>(memalign(32, Assets::SPLASH_RAW_SIZE));
    lzssDecompress(g_splash_lzss, g_splash_lzss_size, splashRaw_, Assets::SPLASH_RAW_SIZE);
    DCFlushRange(splashRaw_, Assets::SPLASH_RAW_SIZE);

    GX_InitTexObj(&atlasTex_, atlasRaw_, Assets::ATLAS_W, Assets::ATLAS_H, GX_TF_RGBA8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObjFilterMode(&atlasTex_, GX_NEAR, GX_NEAR);

    GX_InitTexObj(&splashTex_, splashRaw_, Assets::SPLASH_W, Assets::SPLASH_H, GX_TF_RGB565, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObjFilterMode(&splashTex_, GX_NEAR, GX_NEAR);

    GX_InvalidateTexAll();
    refreshAspectMode();
}

void GxRenderer::shutdown() {
    GX_DrawDone();
    std::free(atlasRaw_); atlasRaw_ = nullptr;
    std::free(splashRaw_); splashRaw_ = nullptr;
    std::free(gpFifo_); gpFifo_ = nullptr;
}

void GxRenderer::refreshAspectMode() {
    int mode = g_save.settings().aspectMode;
    int nextW = 360;
    if (mode == 2) nextW = 480;
    else if (mode == 1) nextW = 360;
    else nextW = (CONF_GetAspectRatio() == CONF_ASPECT_16_9) ? 480 : 360;

    if (nextW != viewW_) {
        viewW_ = nextW;
        g_input.setVRes(viewW_);
    }
    updateProjection();
}

void GxRenderer::updateProjection() {
    Mtx44 proj;
    guOrtho(proj, 0.0f, 270.0f, 0.0f, static_cast<f32>(viewW_), 0.0f, 300.0f);
    GX_LoadProjectionMtx(proj, GX_ORTHOGRAPHIC);
}

void GxRenderer::beginFrame(uint32_t clearColor) {
    u8 r, g, b, a;
    splitRgb(clearColor, 1.0f, r, g, b, a);
    GXColor bg = { r, g, b, 255 };
    GX_SetCopyClear(bg, 0x00ffffff);
    GX_SetViewport(0, 0, rmode_->fbWidth, rmode_->efbHeight, 0, 1);
    GX_SetScissor(0, 0, rmode_->fbWidth, rmode_->efbHeight);
    GX_InvVtxCache();
    GX_InvalidateTexAll();
    updateProjection();

    curPipeline_ = -1;
    setScreenSpace();
}

void GxRenderer::endFrame() {
    GX_DrawDone();
    GX_CopyDisp(frameBuffer_[fb_], GX_TRUE);
    VIDEO_SetNextFramebuffer(frameBuffer_[fb_]);
    if (firstFrame_) {
        VIDEO_SetBlack(false);
        firstFrame_ = false;
    }
    VIDEO_Flush();
    VIDEO_WaitVSync();
    fb_ ^= 1;
}

void GxRenderer::setScreenSpace() {
    Mtx mv;
    guMtxIdentity(mv);
    guMtxTransApply(mv, mv, 0.0f, 0.0f, -5.0f);
    GX_LoadPosMtxImm(mv, GX_PNMTX0);
}

void GxRenderer::setWorldSpace(float camX, float camY, float zoom) {
    Mtx mv, sc, tr;
    guMtxTrans(mv, -camX, -camY, 0.0f);
    guMtxScale(sc, zoom, zoom, 1.0f);
    guMtxConcat(sc, mv, mv);
    guMtxTrans(tr, static_cast<f32>(viewW_) * 0.5f, 135.0f, -5.0f);
    guMtxConcat(tr, mv, mv);
    GX_LoadPosMtxImm(mv, GX_PNMTX0);
}

void GxRenderer::setModeSolid() {
    if (curPipeline_ != 0) {
        curPipeline_ = 0;
        GX_ClearVtxDesc();
        GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
        GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
        GX_SetNumChans(1);
        GX_SetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_VTX, GX_SRC_VTX, 0, GX_DF_NONE, GX_AF_NONE);
        GX_SetNumTexGens(0);
        GX_SetNumTevStages(1);
        GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
        GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
    }
    if (curBlend_ != BlendMode::Alpha) {
        curBlend_ = BlendMode::Alpha;
        GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
    }
}

void GxRenderer::setModeTextured(bool splashTex, BlendMode blend, TintMode tintMode) {
    int targetPipe = splashTex ? 3 : (tintMode == TintMode::Fill ? 2 : 1);
    if (curPipeline_ != targetPipe) {
        curPipeline_ = targetPipe;
        GX_ClearVtxDesc();
        GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
        GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
        GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
        GX_SetNumChans(1);
        GX_SetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_VTX, GX_SRC_VTX, 0, GX_DF_NONE, GX_AF_NONE);
        GX_SetNumTexGens(1);
        GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
        GX_SetNumTevStages(1);
        GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
        GX_LoadTexObj(splashTex ? &splashTex_ : &atlasTex_, GX_TEXMAP0);

        if (tintMode == TintMode::Fill && !splashTex) {
            // Solid fill RGB from vertex color, alpha = texAlpha * vertexAlpha
            GX_SetTevColorIn(GX_TEVSTAGE0, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO, GX_CC_RASC);
            GX_SetTevColorOp(GX_TEVSTAGE0, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
            GX_SetTevAlphaIn(GX_TEVSTAGE0, GX_CA_ZERO, GX_CA_TEXA, GX_CA_RASA, GX_CA_ZERO);
            GX_SetTevAlphaOp(GX_TEVSTAGE0, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
        } else {
            GX_SetTevOp(GX_TEVSTAGE0, GX_MODULATE);
        }
    }
    if (curBlend_ != blend) {
        curBlend_ = blend;
        if (blend == BlendMode::Additive) {
            GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_ONE, GX_LO_CLEAR);
        } else {
            GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
        }
    }
}

void GxRenderer::fillRect(float x, float y, float w, float h, uint32_t rgb, float alpha) {
    if (w <= 0.0f || h <= 0.0f || alpha <= 0.0f) return;
    setModeSolid();
    u8 r, g, b, a;
    splitRgb(rgb, alpha, r, g, b, a);
    GX_Begin(GX_QUADS, GX_VTXFMT1, 4);
        GX_Position2f32(x, y);         GX_Color4u8(r, g, b, a);
        GX_Position2f32(x + w, y);     GX_Color4u8(r, g, b, a);
        GX_Position2f32(x + w, y + h); GX_Color4u8(r, g, b, a);
        GX_Position2f32(x, y + h);     GX_Color4u8(r, g, b, a);
    GX_End();
}

void GxRenderer::strokeRect(float x, float y, float w, float h, float t, uint32_t rgb, float alpha) {
    if (w <= 0.0f || h <= 0.0f || alpha <= 0.0f) return;
    fillRect(x, y, w, t, rgb, alpha);
    fillRect(x, y + h - t, w, t, rgb, alpha);
    fillRect(x, y + t, t, std::max(0.0f, h - 2.0f * t), rgb, alpha);
    fillRect(x + w - t, y + t, t, std::max(0.0f, h - 2.0f * t), rgb, alpha);
}

void GxRenderer::fillEllipse(float cx, float cy, float rx, float ry, uint32_t rgb, float alpha, int segments) {
    if (rx <= 0.0f || ry <= 0.0f || alpha <= 0.0f) return;
    setModeSolid();
    u8 r, g, b, a;
    splitRgb(rgb, alpha, r, g, b, a);
    GX_Begin(GX_TRIANGLEFAN, GX_VTXFMT1, segments + 2);
        GX_Position2f32(cx, cy); GX_Color4u8(r, g, b, a);
        for (int i = 0; i <= segments; ++i) {
            float ang = (2.0f * PI_F * i) / static_cast<float>(segments);
            GX_Position2f32(cx + std::cos(ang) * rx, cy + std::sin(ang) * ry);
            GX_Color4u8(r, g, b, a);
        }
    GX_End();
}

void GxRenderer::fillCircle(float cx, float cy, float radius, uint32_t rgb, float alpha, int segments) {
    fillEllipse(cx, cy, radius, radius, rgb, alpha, segments);
}

void GxRenderer::strokeEllipse(float cx, float cy, float rx, float ry, float thickness, uint32_t rgb, float alpha, int segments) {
    if (rx <= 0.0f || ry <= 0.0f || alpha <= 0.0f) return;
    for (int i = 0; i < segments; ++i) {
        float a0 = (2.0f * PI_F * i) / static_cast<float>(segments);
        float a1 = (2.0f * PI_F * (i + 1)) / static_cast<float>(segments);
        drawLine(cx + std::cos(a0) * rx, cy + std::sin(a0) * ry,
                 cx + std::cos(a1) * rx, cy + std::sin(a1) * ry,
                 thickness, rgb, alpha);
    }
}

void GxRenderer::strokeCircle(float cx, float cy, float radius, float thickness, uint32_t rgb, float alpha, int segments) {
    strokeEllipse(cx, cy, radius, radius, thickness, rgb, alpha, segments);
}

void GxRenderer::drawLine(float x0, float y0, float x1, float y1, float thickness, uint32_t rgb, float alpha) {
    if (alpha <= 0.0f) return;
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len = std::hypot(dx, dy);
    if (len < 0.001f) return;
    float hw = thickness * 0.5f;
    float nx = (-dy / len) * hw;
    float ny = (dx / len) * hw;

    setModeSolid();
    u8 r, g, b, a;
    splitRgb(rgb, alpha, r, g, b, a);
    GX_Begin(GX_QUADS, GX_VTXFMT1, 4);
        GX_Position2f32(x0 + nx, y0 + ny); GX_Color4u8(r, g, b, a);
        GX_Position2f32(x1 + nx, y1 + ny); GX_Color4u8(r, g, b, a);
        GX_Position2f32(x1 - nx, y1 - ny); GX_Color4u8(r, g, b, a);
        GX_Position2f32(x0 - nx, y0 - ny); GX_Color4u8(r, g, b, a);
    GX_End();
}

void GxRenderer::fillTriangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t rgb, float alpha) {
    if (alpha <= 0.0f) return;
    setModeSolid();
    u8 r, g, b, a;
    splitRgb(rgb, alpha, r, g, b, a);
    GX_Begin(GX_TRIANGLES, GX_VTXFMT1, 3);
        GX_Position2f32(x0, y0); GX_Color4u8(r, g, b, a);
        GX_Position2f32(x1, y1); GX_Color4u8(r, g, b, a);
        GX_Position2f32(x2, y2); GX_Color4u8(r, g, b, a);
    GX_End();
}

void GxRenderer::drawArc(float cx, float cy, float radius, float startAng, float endAng, float thickness, uint32_t rgb, float alpha, int segments) {
    if (radius <= 0.0f || alpha <= 0.0f || segments <= 0) return;
    for (int i = 0; i < segments; ++i) {
        float t0 = static_cast<float>(i) / static_cast<float>(segments);
        float t1 = static_cast<float>(i + 1) / static_cast<float>(segments);
        float a0 = startAng + (endAng - startAng) * t0;
        float a1 = startAng + (endAng - startAng) * t1;
        drawLine(cx + std::cos(a0) * radius, cy + std::sin(a0) * radius,
                 cx + std::cos(a1) * radius, cy + std::sin(a1) * radius,
                 thickness, rgb, alpha);
    }
}

void GxRenderer::drawSplash(float x, float y, float w, float h, float alpha) {
    if (alpha <= 0.0f) return;
    setModeTextured(true, BlendMode::Alpha, TintMode::Multiply);
    u8 r = 255, g = 255, b = 255, a = static_cast<u8>(std::max(0, std::min(255, static_cast<int>(alpha * 255.0f))));
    const float vMax = 270.0f / static_cast<float>(Assets::SPLASH_H);
    GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
        GX_Position2f32(x, y);         GX_Color4u8(r, g, b, a); GX_TexCoord2f32(0.0f, 0.0f);
        GX_Position2f32(x + w, y);     GX_Color4u8(r, g, b, a); GX_TexCoord2f32(1.0f, 0.0f);
        GX_Position2f32(x + w, y + h); GX_Color4u8(r, g, b, a); GX_TexCoord2f32(1.0f, vMax);
        GX_Position2f32(x, y + h);     GX_Color4u8(r, g, b, a); GX_TexCoord2f32(0.0f, vMax);
    GX_End();
}

void GxRenderer::drawSprite(
    Assets::TexId id,
    float x,
    float y,
    int frame,
    float scaleX,
    float scaleY,
    float rotationRad,
    uint32_t tintRgb,
    float alpha,
    bool flipX,
    float originX,
    float originY,
    BlendMode blend,
    TintMode tintMode,
    float cropTopFrac
) {
    if (id >= Assets::TexId::COUNT || alpha <= 0.0f || cropTopFrac <= 0.0f) return;
    const auto& sp = Assets::SPRITES[static_cast<int>(id)];
    int fc = sp.frameCount > 0 ? sp.frameCount : 1;
    int f = ((frame % fc) + fc) % fc;

    float fw = static_cast<float>(sp.frameW);
    float fh = static_cast<float>(sp.frameH);
    float w = fw * scaleX;
    float h = fh * scaleY;

    float sx = static_cast<float>(sp.x + f * sp.frameW);
    float sy = static_cast<float>(sp.y);
    float u0 = sx / static_cast<float>(Assets::ATLAS_W);
    float u1 = (sx + fw) / static_cast<float>(Assets::ATLAS_W);
    float v0 = sy / static_cast<float>(Assets::ATLAS_H);
    float v1 = (sy + fh) / static_cast<float>(Assets::ATLAS_H);
    if (flipX) std::swap(u0, u1);

    float lx0 = -originX * w;
    float ly0 = -originY * h;
    float lx1 = lx0 + w;
    float ly1 = ly0 + h;
    if (cropTopFrac < 1.0f) {
        ly1 = ly0 + h * cropTopFrac;
        v1 = v0 + (v1 - v0) * cropTopFrac;
    }
    float p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y;
    if (std::fabs(rotationRad) < 0.0001f) {
        p0x = x + lx0; p0y = y + ly0;
        p1x = x + lx1; p1y = y + ly0;
        p2x = x + lx1; p2y = y + ly1;
        p3x = x + lx0; p3y = y + ly1;
    } else {
        float c = std::cos(rotationRad);
        float s = std::sin(rotationRad);
        p0x = x + lx0 * c - ly0 * s; p0y = y + lx0 * s + ly0 * c;
        p1x = x + lx1 * c - ly0 * s; p1y = y + lx1 * s + ly0 * c;
        p2x = x + lx1 * c - ly1 * s; p2y = y + lx1 * s + ly1 * c;
        p3x = x + lx0 * c - ly1 * s; p3y = y + lx0 * s + ly1 * c;
    }

    setModeTextured(false, blend, tintMode);
    u8 r, g, b, a;
    splitRgb(tintRgb, alpha, r, g, b, a);
    GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
        GX_Position2f32(p0x, p0y); GX_Color4u8(r, g, b, a); GX_TexCoord2f32(u0, v0);
        GX_Position2f32(p1x, p1y); GX_Color4u8(r, g, b, a); GX_TexCoord2f32(u1, v0);
        GX_Position2f32(p2x, p2y); GX_Color4u8(r, g, b, a); GX_TexCoord2f32(u1, v1);
        GX_Position2f32(p3x, p3y); GX_Color4u8(r, g, b, a); GX_TexCoord2f32(u0, v1);
    GX_End();
}

void GxRenderer::drawSpriteSized(
    Assets::TexId id,
    float x,
    float y,
    float w,
    float h,
    int frame,
    uint32_t tintRgb,
    float alpha,
    float originX,
    float originY
) {
    if (id >= Assets::TexId::COUNT) return;
    const auto& sp = Assets::SPRITES[static_cast<int>(id)];
    drawSprite(id, x, y, frame, w / static_cast<float>(sp.frameW), h / static_cast<float>(sp.frameH),
               0.0f, tintRgb, alpha, false, originX, originY);
}

void GxRenderer::drawSpriteKey(
    const char* key,
    float x,
    float y,
    int frame,
    float scaleX,
    float scaleY,
    float rotationRad,
    uint32_t tintRgb,
    float alpha,
    bool flipX,
    float originX,
    float originY,
    BlendMode blend,
    TintMode tintMode,
    float cropTopFrac
) {
    Assets::TexId id = Assets::findTexId(key);
    if (id != Assets::TexId::COUNT) {
        drawSprite(id, x, y, frame, scaleX, scaleY, rotationRad, tintRgb, alpha, flipX, originX, originY, blend, tintMode, cropTopFrac);
    } else if (isPocketWatchIconKey(key)) {
        drawPocketWatchIcon(*this, x, y, scaleX, scaleY, alpha, originX, originY);
    }
}

void GxRenderer::measureText(const std::string& text, float size, float maxWidth, float& outW, float& outH) const {
    auto lines = wrapTextLines(text, size, maxWidth);
    float scale = size / 8.0f;
    float charAdv = 6.0f * scale;
    float lineStep = 10.0f * scale;
    float maxL = 0.0f;
    for (const auto& ln : lines) {
        float lw = static_cast<float>(ln.size()) * charAdv;
        if (lw > maxL) maxL = lw;
    }
    outW = maxL;
    outH = lines.empty() ? 0.0f : (static_cast<float>(lines.size() - 1) * lineStep + 7.0f * scale);
}

void GxRenderer::drawText(
    float x,
    float y,
    const std::string& text,
    float size,
    uint32_t color,
    float originX,
    float originY,
    float maxWidth,
    float alpha
) {
    if (text.empty() || alpha <= 0.0f) return;
    auto lines = wrapTextLines(text, size, maxWidth);
    const auto& fsp = Assets::SPRITES[static_cast<int>(Assets::TexId::pixel_font)];
    float scale = size / 8.0f;
    float cellW = 6.0f * scale;
    float cellH = 8.0f * scale;
    float lineStep = 10.0f * scale;

    float maxL = 0.0f;
    for (const auto& ln : lines) {
        float lw = static_cast<float>(ln.size()) * cellW;
        if (lw > maxL) maxL = lw;
    }
    float totalH = static_cast<float>(lines.size() - 1) * lineStep + 7.0f * scale;

    float baseX = std::round(x) - originX * maxL;
    float baseY = std::round(y) - originY * totalH;

    setModeTextured(false, BlendMode::Alpha, TintMode::Multiply);
    u8 r, g, b, a;
    splitRgb(color, alpha, r, g, b, a);

    const float invW = 1.0f / static_cast<float>(Assets::ATLAS_W);
    const float invH = 1.0f / static_cast<float>(Assets::ATLAS_H);

    for (size_t li = 0; li < lines.size(); ++li) {
        const auto& ln = lines[li];
        if (ln.empty()) continue;
        float lw = static_cast<float>(ln.size()) * cellW;
        float lx = baseX + ((originX == 0.5f) ? (maxL - lw) * 0.5f : (originX == 1.0f ? (maxL - lw) : 0.0f));
        float ly = baseY + static_cast<float>(li) * lineStep;

        GX_Begin(GX_QUADS, GX_VTXFMT0, static_cast<u16>(ln.size() * 4));
        for (size_t ci = 0; ci < ln.size(); ++ci) {
            int idx = glyphIndex(ln[ci]);
            int col = idx % 16;
            int row = idx / 16;
            float sx = static_cast<float>(fsp.x + col * 6);
            float sy = static_cast<float>(fsp.y + row * 8);
            float u0 = sx * invW;
            float u1 = (sx + 6.0f) * invW;
            float v0 = sy * invH;
            float v1 = (sy + 8.0f) * invH;
            float px = lx + static_cast<float>(ci) * cellW;

            GX_Position2f32(px, ly);               GX_Color4u8(r, g, b, a); GX_TexCoord2f32(u0, v0);
            GX_Position2f32(px + cellW, ly);       GX_Color4u8(r, g, b, a); GX_TexCoord2f32(u1, v0);
            GX_Position2f32(px + cellW, ly + cellH); GX_Color4u8(r, g, b, a); GX_TexCoord2f32(u1, v1);
            GX_Position2f32(px, ly + cellH);       GX_Color4u8(r, g, b, a); GX_TexCoord2f32(u0, v1);
        }
        GX_End();
    }
}

void GxRenderer::drawOutlinedText(
    float x,
    float y,
    const std::string& text,
    float size,
    uint32_t color,
    uint32_t borderColor,
    float originX,
    float originY,
    float maxWidth,
    float alpha
) {
    float bw = std::max(1.0f, std::round(size / 8.0f));
    static const int offs[8][2] = { {-1,-1},{0,-1},{1,-1},{-1,0},{1,0},{-1,1},{0,1},{1,1} };
    for (const auto& o : offs) {
        drawText(x + o[0] * bw, y + o[1] * bw, text, size, borderColor, originX, originY, maxWidth, alpha);
    }
    drawText(x, y, text, size, color, originX, originY, maxWidth, alpha);
}

void GxRenderer::drawPointerCursor() {
    const auto& m = g_input.menu();
    if (!m.pointerValid) return;
    setScreenSpace();
    drawSprite(Assets::TexId::wii_pointer, m.pointerX, m.pointerY, 0, 1.0f, 1.0f, 0.0f, 0xffffff, 1.0f, false, 0.0f, 0.0f);
}
