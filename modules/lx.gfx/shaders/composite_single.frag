#version 450
#extension GL_GOOGLE_include_directive : require

// Single-pass identity composite. A whole-target frame whose draws all draw opaque,
// untinted sRGB content through no colour transform and no blur composites straight into
// the scanout buffer instead of through the linear intermediate — this shader runs
// composite.frag's fragment math verbatim, then produces exactly what the two-pass path
// would have written to the scanout buffer: the F16 linear intermediate's store
// (R16G16B16A16_SFLOAT, `k_linear_format`) is emulated bit for bit with packHalf2x16, and
// encode.frag's encode runs on the stored value. One pass replaces the composite + encode
// pair; the intermediate is not written and the encode pass is not recorded.
//
// Frames that blend against their destination are not eligible: the two-pass path blends
// against the intermediate's linear light, this pass would blend against encoded values —
// the sRGB-in-linear blending error the intermediate exists to avoid. Eligibility is the
// compositor's `single_pass_eligible`; lowered draws (coverage, rounded solids) blend
// premultiplied and are excluded with the rest, so the `k_lowered` branches are not here.
//
// Curves must match composite.frag's decode and encode.frag's encode, and both
// lx::to_linear / lx::from_linear in lx.foundation/types.cppm.

layout(push_constant) uniform quad_push {
    vec4 dst;
    vec2 target;
    float opacity;
    float use_solid; // 1: a solid draw, `solid` replaces the sample
    vec4 src_uv;
    vec4 tint;
    vec4 src_bounds;  // u_lo, v_lo, u_hi, v_hi — half-texel inset sampling bounds
    int transfer;     // 0 linear, 1 sRGB, 2 gamma 2.2, 3 PQ, 4 HLG
    int downsample;   // 1: the area filter (downsample.glsl)
    vec2 uv_dy;
    vec4 solid;      // premultiplied, encoded colour of a solid draw
    float radius;     // unused here; kept so the block matches composite.frag's offsets
    int out_transfer; // the output encode (encode.frag's `encode_push.transfer`)
} push;

layout(set = 0, binding = 0) uniform sampler2D surface_texture;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

#include "downsample.glsl"

vec3 srgb_to_linear(vec3 v) {
    return mix(v / 12.92, pow((max(v, vec3(0.0)) + 0.055) / 1.055, vec3(2.4)),
               greaterThan(v, vec3(0.04045)));
}

vec3 pq_to_linear(vec3 v) {
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 4096.0 * 32.0;
    const float c3 = 2392.0 / 4096.0 * 32.0;
    vec3 e = pow(max(v, vec3(0.0)), vec3(1.0 / m2));
    vec3 num = max(e - c1, vec3(0.0));
    vec3 den = max(c2 - c3 * e, vec3(1e-6));
    return pow(num / den, vec3(1.0 / m1));
}

vec3 hlg_to_linear(vec3 v) {
    const float a = 0.17883277;
    const float b = 0.28466892;
    const float c = 0.55991073;
    vec3 lo = (v * v) / 3.0;
    vec3 hi = (exp((v - c) / a) + b) / 12.0;
    return mix(lo, hi, greaterThan(v, vec3(0.5)));
}

vec3 decode(vec3 v) {
    if (push.transfer == 0) return v;
    if (push.transfer == 2) return pow(max(v, vec3(0.0)), vec3(2.2));
    if (push.transfer == 3) return pq_to_linear(v);
    if (push.transfer == 4) return hlg_to_linear(v);
    return srgb_to_linear(v);
}

vec3 linear_to_srgb(vec3 v) {
    return mix(v * 12.92, 1.055 * pow(max(v, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055,
               greaterThan(v, vec3(0.0031308)));
}

vec3 linear_to_pq(vec3 v) {
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 4096.0 * 32.0;
    const float c3 = 2392.0 / 4096.0 * 32.0;
    vec3 y = pow(max(v, vec3(0.0)), vec3(m1));
    return pow((c1 + c2 * y) / (1.0 + c3 * y), vec3(m2));
}

vec3 linear_to_hlg(vec3 v) {
    const float a = 0.17883277;
    const float b = 0.28466892;
    const float c = 0.55991073;
    vec3 lo = sqrt(3.0 * max(v, vec3(0.0)));
    vec3 hi = a * log(max(12.0 * v - b, vec3(1e-6))) + c;
    return mix(lo, hi, greaterThan(v, vec3(1.0 / 12.0)));
}

// The F16 intermediate's store, emulated: the attachment converts to R16G16B16A16_SFLOAT
// by truncation — round toward zero (measured against the intermediate path: packHalf2x16's
// round-to-nearest-even read one level bright). A float32's binary16 truncation keeps the
// sign, rebiases the exponent (127 → 15) and keeps the mantissa's top ten bits; below
// binary16's smallest normal it truncates into the subnormals, past binary16's largest
// finite it saturates there. unpackHalf2x16 widens the bits back to float32 exactly.
float f16_store(float v) {
    const uint b = floatBitsToUint(v);
    const uint sign = (b >> 16u) & 0x8000u;
    const uint e8 = (b >> 23u) & 0xFFu;
    const uint m23 = b & 0x7FFFFFu;
    uint h;
    if (e8 >= 113u && e8 <= 142u) {
        h = sign | ((e8 - 112u) << 10u) | (m23 >> 13u);
    } else if (e8 > 142u) {
        h = sign | 0x7BFFu; // binary16's largest finite (colours stay far below it)
    } else {
        // Subnormal or zero: units of 2^-24, truncating the 24-bit significand.
        const uint shift = 126u - e8;
        h = shift < 24u ? sign | (((0x800000u | m23) >> shift) & 0x3FFu) : sign;
    }
    return unpackHalf2x16(h).x;
}

vec4 f16_store(vec4 v) {
    return vec4(f16_store(v.x), f16_store(v.y), f16_store(v.z), f16_store(v.w));
}

void main() {
    // composite.frag verbatim from here to the premultiplied linear result. A solid draw
    // (wp_single_pixel_buffer_v1) takes the colour a 1x1 texture would hold and goes
    // through the same decode, tint and opacity.
    vec4 texel = push.use_solid > 0.5
                     ? push.solid
                     : sample_source(surface_texture, v_uv, push.src_bounds,
                                     push.src_uv.zw / push.dst.z, push.uv_dy / push.dst.w,
                                     push.downsample);

    // Client buffers are premultiplied, but a transfer function is defined on the
    // unpremultiplied signal — decoding premultiplied values would bend partially
    // transparent pixels toward black.
    vec3 straight = texel.a > 0.0 ? texel.rgb / texel.a : texel.rgb;
    vec3 lin = decode(straight);

    // Tint and opacity scale light, so they apply after decoding. The tint's color
    // channels are treated as linear multipliers.
    float alpha = texel.a * push.opacity * push.tint.a;
    const vec4 linear = vec4(lin * push.tint.rgb * alpha, alpha);

    // The intermediate would have stored this premultiplied linear value; the encode pass
    // would have read it back, unpremultiplied, encoded, and re-premultiplied.
    const vec4 stored = f16_store(linear);
    vec3 unpre = stored.a > 0.0 ? stored.rgb / stored.a : stored.rgb;

    vec3 encoded;
    if (push.out_transfer == 0) {
        encoded = unpre;
    } else if (push.out_transfer == 2) {
        encoded = pow(max(unpre, vec3(0.0)), vec3(1.0 / 2.2));
    } else if (push.out_transfer == 3) {
        encoded = linear_to_pq(unpre);
    } else if (push.out_transfer == 4) {
        encoded = linear_to_hlg(unpre);
    } else {
        encoded = linear_to_srgb(unpre);
    }

    out_color = vec4(encoded * stored.a, stored.a);
}
