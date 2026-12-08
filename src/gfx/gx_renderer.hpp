#pragma once
#include "assets_meta.hpp"
#include <cstdint>
#include <gccore.h>
#include <string>

enum class BlendMode : uint8_t { Alpha = 0, Additive };
enum class TintMode : uint8_t { Multiply = 0, Fill };

class GxRenderer {
public:
    void init();
    void shutdown();
    void refreshAspectMode();

    int viewWidth() const { return viewW_; }
    int viewHeight() const { return 270; }
    bool isWidescreen() const { return viewW_ == 480; }
    float menuOffsetX() const { return static_cast<float>(viewW_ - 360) * 0.5f; }

    void beginFrame(uint32_t clearColor = 0x0b0917);
    void endFrame();

    // Switch between screen space (0..viewW, 0..270) and world space (camera centered at camX, camY with zoom)
    void setScreenSpace();
    void setWorldSpace(float camX, float camY, float zoom);

    // Primitives
    void fillRect(float x, float y, float w, float h, uint32_t rgb, float alpha = 1.0f);
    void strokeRect(float x, float y, float w, float h, float thickness, uint32_t rgb, float alpha = 1.0f);
    void fillCircle(float cx, float cy, float radius, uint32_t rgb, float alpha = 1.0f, int segments = 20);
    void strokeCircle(float cx, float cy, float radius, float thickness, uint32_t rgb, float alpha = 1.0f, int segments = 24);
    void fillEllipse(float cx, float cy, float rx, float ry, uint32_t rgb, float alpha = 1.0f, int segments = 20);
    void strokeEllipse(float cx, float cy, float rx, float ry, float thickness, uint32_t rgb, float alpha = 1.0f, int segments = 20);
    void drawLine(float x0, float y0, float x1, float y1, float thickness, uint32_t rgb, float alpha = 1.0f);
    void fillTriangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t rgb, float alpha = 1.0f);
    void drawArc(float cx, float cy, float radius, float startAng, float endAng, float thickness, uint32_t rgb, float alpha = 1.0f, int segments = 16);

    // Sprites & Splash
    void drawSplash(float x, float y, float w, float h, float alpha = 1.0f);

    void drawSprite(
        Assets::TexId id,
        float x,
        float y,
        int frame = 0,
        float scaleX = 1.0f,
        float scaleY = 1.0f,
        float rotationRad = 0.0f,
        uint32_t tintRgb = 0xffffff,
        float alpha = 1.0f,
        bool flipX = false,
        float originX = 0.5f,
        float originY = 0.5f,
        BlendMode blend = BlendMode::Alpha,
        TintMode tintMode = TintMode::Multiply,
        float cropTopFrac = 1.0f // draw only the top fraction of the frame (0..1)
    );

    void drawSpriteSized(
        Assets::TexId id,
        float x,
        float y,
        float w,
        float h,
        int frame = 0,
        uint32_t tintRgb = 0xffffff,
        float alpha = 1.0f,
        float originX = 0.5f,
        float originY = 0.5f
    );

    void drawSpriteKey(
        const char* key,
        float x,
        float y,
        int frame = 0,
        float scaleX = 1.0f,
        float scaleY = 1.0f,
        float rotationRad = 0.0f,
        uint32_t tintRgb = 0xffffff,
        float alpha = 1.0f,
        bool flipX = false,
        float originX = 0.5f,
        float originY = 0.5f,
        BlendMode blend = BlendMode::Alpha,
        TintMode tintMode = TintMode::Multiply,
        float cropTopFrac = 1.0f
    );

    // Pixel Font (matches Phaser PixelFont.ts)
    void drawText(
        float x,
        float y,
        const std::string& text,
        float size = 8.0f,
        uint32_t color = 0xffffff,
        float originX = 0.0f,
        float originY = 0.0f,
        float maxWidth = 0.0f,
        float alpha = 1.0f
    );

    void drawOutlinedText(
        float x,
        float y,
        const std::string& text,
        float size = 8.0f,
        uint32_t color = 0xffffff,
        uint32_t borderColor = 0x000000,
        float originX = 0.0f,
        float originY = 0.0f,
        float maxWidth = 0.0f,
        float alpha = 1.0f
    );

    void measureText(const std::string& text, float size, float maxWidth, float& outW, float& outH) const;

    void drawPointerCursor();

private:
    void setModeSolid();
    void setModeTextured(bool splashTex, BlendMode blend, TintMode tintMode);
    void updateProjection();

    int viewW_ = 360;
    GXRModeObj* rmode_ = nullptr;
    void* frameBuffer_[2] = { nullptr, nullptr };
    void* gpFifo_ = nullptr;
    uint32_t fb_ = 0;
    bool firstFrame_ = true;

    uint8_t* atlasRaw_ = nullptr;
    uint8_t* splashRaw_ = nullptr;
    GXTexObj atlasTex_{};
    GXTexObj splashTex_{};

    int curPipeline_ = -1; // 0=solid, 1=tex_mul, 2=tex_fill, 3=splash
    BlendMode curBlend_ = BlendMode::Alpha;
};

extern GxRenderer g_gfx;
