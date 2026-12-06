#pragma once

#include "common.h"

#include <d2d1helper.h>

#include <cmath>

// The edits applied to one image, and the geometry that turns them into pixels.
//
// Coordinates: the stored bitmap is centred on the origin, then oriented
// (quarter turns and flips: `Orient`), then straightened (rotated by `angle`
// degrees, clockwise on screen). The crop is an axis-aligned rectangle in that
// straightened space, in image pixels, and always lies inside the rotated image.

constexpr int kAdjustCount = 7;

struct Adjust {
    float values[kAdjustCount] = {};  // exposure (EV), contrast, highlights, shadows, temperature, tint, saturation
    bool operator==(const Adjust&) const = default;
    bool Any() const
    {
        for (float v : values)
            if (v != 0.f) return true;
        return false;
    }
};

struct Box {
    float l = 0, t = 0, r = 0, b = 0;
    bool operator==(const Box&) const = default;
    float W() const { return r - l; }
    float H() const { return b - t; }
    float Cx() const { return (l + r) / 2; }
    float Cy() const { return (t + b) / 2; }
    static Box Centered(float cx, float cy, float w, float h) { return { cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2 }; }
};

enum class Aspect { Free, Original, Square, FourThree, ThreeTwo, SixteenNine };
constexpr int kAspectCount = 6;

struct EditState {
    Adjust adjust;
    Orient orient;       // quarter turns and flips on top of the file's own orientation
    float angle = 0;     // straighten, degrees
    bool cropped = false;
    Box crop;            // valid when cropped
    Aspect aspect = Aspect::Free;
    UINT longEdge = 0;   // resize on save; 0 keeps the size
    bool operator==(const EditState&) const = default;
};

namespace geo {

constexpr float kPi = 3.14159265358979f;
constexpr float kMargin = 1.f;  // keep crops a pixel inside the rotated edge, so no edge pixel is part-empty

// Size of the image after orientation.
inline D2D1_SIZE_F Oriented(UINT w, UINT h, const Orient& total)
{
    return total.SwapsAxes() ? D2D1::SizeF(static_cast<float>(h), static_cast<float>(w))
                             : D2D1::SizeF(static_cast<float>(w), static_cast<float>(h));
}

// Is the rectangle inside the image (W x H, rotated by angle)?
inline bool Inside(const Box& box, float W, float H, float angle)
{
    const float a = -angle * kPi / 180.f, c = std::cos(a), s = std::sin(a);
    const float margin = angle == 0 ? 0.f : kMargin;  // unrotated edges are exact
    const float hw = W / 2 - margin + 0.01f, hh = H / 2 - margin + 0.01f;
    const float xs[] = { box.l, box.r }, ys[] = { box.t, box.b };
    for (float x : xs)
        for (float y : ys) {
            const float px = x * c - y * s, py = x * s + y * c;
            if (std::fabs(px) > hw || std::fabs(py) > hh) return false;
        }
    return true;
}

// The largest centred rectangle with aspect ratio `ratio` (w/h) inside the rotated image.
inline Box MaxInscribed(float ratio, float W, float H, float angle)
{
    const float a = angle * kPi / 180.f, c = std::fabs(std::cos(a)), s = std::fabs(std::sin(a));
    const float hw = W - 2 * kMargin, hh = H - 2 * kMargin;
    float h = std::min(hw / (ratio * c + s), hh / (ratio * s + c));
    if (angle == 0) h = std::min(H, W / ratio);  // no rotation: the edges are exact
    return Box::Centered(0, 0, h * ratio, h);
}

// Moves and shrinks a rectangle until it lies inside the rotated image.
inline Box FitInside(Box box, float W, float H, float angle)
{
    if (Inside(box, W, H, angle)) return box;
    // Bring the centre inside first, keeping a sliver of size.
    auto shrunk = [](const Box& b, float k) { return Box::Centered(b.Cx(), b.Cy(), b.W() * k, b.H() * k); };
    if (!Inside(shrunk(box, 0.001f), W, H, angle)) {
        float lo = 0, hi = 1;  // fraction of the way to the origin
        for (int i = 0; i < 24; ++i) {
            const float m = (lo + hi) / 2;
            const Box moved = Box::Centered(box.Cx() * (1 - m), box.Cy() * (1 - m), box.W() * 0.001f, box.H() * 0.001f);
            (Inside(moved, W, H, angle) ? hi : lo) = m;
        }
        box = Box::Centered(box.Cx() * (1 - hi), box.Cy() * (1 - hi), box.W(), box.H());
    }
    float lo = 0, hi = 1;  // scale about the centre
    for (int i = 0; i < 24; ++i) {
        const float m = (lo + hi) / 2;
        (Inside(shrunk(box, m), W, H, angle) ? lo : hi) = m;
    }
    return shrunk(box, lo);
}

inline float AspectRatio(Aspect aspect, float W, float H)
{
    switch (aspect) {
    case Aspect::Original: return W / H;
    case Aspect::Square: return 1.f;
    case Aspect::FourThree: return 4.f / 3.f;
    case Aspect::ThreeTwo: return 3.f / 2.f;
    case Aspect::SixteenNine: return 16.f / 9.f;
    default: return 0.f;
    }
}

// The crop that applies: the user's, or the largest one of the image's shape.
inline Box EffectiveCrop(const EditState& s, float W, float H)
{
    if (s.cropped) return s.crop;
    return MaxInscribed(W / H, W, H, s.angle);
}

// Quarter turns and flips move the crop with the image.
inline Box TurnCW(const Box& b) { return { -b.b, b.l, -b.t, b.r }; }   // x' = -y, y' = x
inline Box TurnCCW(const Box& b) { return { b.t, -b.r, b.b, -b.l }; }  // x' = y, y' = -x
inline Box FlipX(const Box& b) { return { -b.r, b.t, -b.l, b.b }; }

// Maps stored bitmap coordinates (in DIPs = image pixels) to straightened space.
inline D2D1::Matrix3x2F ToStraightened(UINT w, UINT h, const Orient& o, float angle)
{
    return D2D1::Matrix3x2F::Translation(-(w / 2.f), -(h / 2.f)) *
           D2D1::Matrix3x2F(static_cast<float>(o.a), static_cast<float>(o.c), static_cast<float>(o.b),
                            static_cast<float>(o.d), 0.f, 0.f) *
           D2D1::Matrix3x2F::Rotation(angle);
}

}  // namespace geo
