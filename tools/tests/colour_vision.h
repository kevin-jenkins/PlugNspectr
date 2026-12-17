// How a colour looks with protanopia or deuteranopia, and how far apart two
// colours look (kevin-jenkins/biltroy-bench-backlog#73).
//
// The simulation is Machado, Oliveira and Fernandes (2009) at full severity,
// applied in linear sRGB. The distance is CIEDE2000 in CIELAB (D65). About
// 2.3 is just noticeable; two curves told apart at a glance want well over
// 10.

#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace colour_vision
{
enum class Vision { normal, protan, deutan };

inline double toLinear (double c) { return c <= 0.04045 ? c / 12.92 : std::pow ((c + 0.055) / 1.055, 2.4); }

// 0xAARRGGBB (alpha ignored) as linear RGB, as the given vision sees it.
inline std::array<double, 3> seen (std::uint32_t argb, Vision v)
{
    const std::array<double, 3> rgb { toLinear (((argb >> 16) & 0xff) / 255.0),
                                      toLinear (((argb >> 8)  & 0xff) / 255.0),
                                      toLinear ((argb & 0xff) / 255.0) };
    static constexpr double protan[3][3] { {  0.152286, 1.052583, -0.204868 },
                                           {  0.114503, 0.786281,  0.099216 },
                                           { -0.003882,-0.048116,  1.051998 } };
    static constexpr double deutan[3][3] { {  0.367322, 0.860646, -0.227968 },
                                           {  0.280085, 0.672501,  0.047413 },
                                           { -0.011820, 0.042940,  0.968881 } };
    if (v == Vision::normal) return rgb;
    const auto& m = v == Vision::protan ? protan : deutan;
    std::array<double, 3> out {};
    for (int i = 0; i < 3; ++i)
    {
        const double x = m[i][0] * rgb[0] + m[i][1] * rgb[1] + m[i][2] * rgb[2];
        out[(size_t) i] = x < 0.0 ? 0.0 : x > 1.0 ? 1.0 : x;
    }
    return out;
}

inline std::array<double, 3> lab (const std::array<double, 3>& l)
{
    const double X = 0.4124 * l[0] + 0.3576 * l[1] + 0.1805 * l[2];
    const double Y = 0.2126 * l[0] + 0.7152 * l[1] + 0.0722 * l[2];
    const double Z = 0.0193 * l[0] + 0.1192 * l[1] + 0.9505 * l[2];
    auto f = [] (double t) { return t > 0.008856 ? std::cbrt (t) : 7.787 * t + 16.0 / 116.0; };
    const double fx = f (X / 0.95047), fy = f (Y), fz = f (Z / 1.08883);
    return { 116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz) };
}

constexpr double kPi = 3.14159265358979323846;

inline double deltaE2000 (const std::array<double, 3>& p, const std::array<double, 3>& q)
{
    auto rad = [] (double d) { return d * kPi / 180.0; };
    auto deg = [] (double r) { return r * 180.0 / kPi; };
    const double L1 = p[0], a1 = p[1], b1 = p[2], L2 = q[0], a2 = q[1], b2 = q[2];
    const double Cb = (std::hypot (a1, b1) + std::hypot (a2, b2)) / 2.0;
    const double G = 0.5 * (1.0 - std::sqrt (std::pow (Cb, 7) / (std::pow (Cb, 7) + std::pow (25.0, 7))));
    const double a1p = (1.0 + G) * a1, a2p = (1.0 + G) * a2;
    const double C1p = std::hypot (a1p, b1), C2p = std::hypot (a2p, b2);
    auto hue = [&] (double b, double ap) { double h = deg (std::atan2 (b, ap)); return h < 0.0 ? h + 360.0 : h; };
    const double h1p = hue (b1, a1p), h2p = hue (b2, a2p);
    const double dLp = L2 - L1, dCp = C2p - C1p;
    double dh = h2p - h1p;
    if (C1p * C2p == 0.0) dh = 0.0;
    else if (dh > 180.0)  dh -= 360.0;
    else if (dh < -180.0) dh += 360.0;
    const double dHp = 2.0 * std::sqrt (C1p * C2p) * std::sin (rad (dh / 2.0));
    const double Lbp = (L1 + L2) / 2.0, Cbp = (C1p + C2p) / 2.0;
    double hbp = h1p + h2p;
    if (C1p * C2p != 0.0)
        hbp = std::abs (h1p - h2p) <= 180.0 ? hbp / 2.0 : (hbp < 360.0 ? (hbp + 360.0) / 2.0 : (hbp - 360.0) / 2.0);
    const double T = 1.0 - 0.17 * std::cos (rad (hbp - 30.0)) + 0.24 * std::cos (rad (2.0 * hbp))
                   + 0.32 * std::cos (rad (3.0 * hbp + 6.0)) - 0.20 * std::cos (rad (4.0 * hbp - 63.0));
    const double dth = 30.0 * std::exp (-std::pow ((hbp - 275.0) / 25.0, 2.0));
    const double Rc = 2.0 * std::sqrt (std::pow (Cbp, 7) / (std::pow (Cbp, 7) + std::pow (25.0, 7)));
    const double Sl = 1.0 + 0.015 * std::pow (Lbp - 50.0, 2.0) / std::sqrt (20.0 + std::pow (Lbp - 50.0, 2.0));
    const double Sc = 1.0 + 0.045 * Cbp, Sh = 1.0 + 0.015 * Cbp * T;
    const double Rt = -std::sin (rad (2.0 * dth)) * Rc;
    return std::sqrt (std::pow (dLp / Sl, 2.0) + std::pow (dCp / Sc, 2.0) + std::pow (dHp / Sh, 2.0)
                      + Rt * (dCp / Sc) * (dHp / Sh));
}

// How far apart two colours look to the given vision.
inline double apart (std::uint32_t x, std::uint32_t y, Vision v) { return deltaE2000 (lab (seen (x, v)), lab (seen (y, v))); }
} // namespace colour_vision
