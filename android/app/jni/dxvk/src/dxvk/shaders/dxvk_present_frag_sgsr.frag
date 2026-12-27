#version 450

// Qualcomm Snapdragon Game Super Resolution (SGSR v1) inspired 1-pass edge-directional
// spatial upscaler + anti-ringing adaptive sharpening for Adreno 650+ swapchain blit.
// Operates on DXVK's unnormalized pixel-coordinate sampler (usePixelCoord = VK_TRUE).

layout(constant_id = 1) const bool s_gamma_bound = true;

layout(binding = 0) uniform sampler2D s_image;
layout(binding = 1) uniform sampler1D s_gamma;

layout(location = 0) in  vec2 i_coord;
layout(location = 0) out vec4 o_color;

layout(push_constant)
uniform present_info_t {
  ivec2 src_offset;
  uvec2 src_extent;
};

float fastLuma(vec3 c) {
  return c.g * 0.5 + (c.r + c.b) * 0.25;
}

float lanczosWeight(float d2) {
  // Fast rational Lanczos-2 approximation (no trig, Adreno FP16-friendly)
  float x = clamp(d2, 0.0, 2.25);
  float w = (1.0 - x * 0.4444444) * (1.0 - x * 0.4444444);
  return w * (1.0 - 0.5 * x);
}

void main() {
  vec2 lo = vec2(src_offset) + vec2(0.5);
  vec2 hi = vec2(src_offset) + vec2(src_extent) - vec2(0.5);
  vec2 px = clamp(vec2(src_offset) + vec2(src_extent) * i_coord, lo, hi);

  // Nearest 2x2 texel centers around px
  vec2 base = floor(px - 0.5) + 0.5;
  vec2 f = px - base; // [0..1]

  vec2 p00 = clamp(base + vec2(0.0, 0.0), lo, hi);
  vec2 p10 = clamp(base + vec2(1.0, 0.0), lo, hi);
  vec2 p01 = clamp(base + vec2(0.0, 1.0), lo, hi);
  vec2 p11 = clamp(base + vec2(1.0, 1.0), lo, hi);

  vec4 s00 = textureLod(s_image, p00, 0.0);
  vec3 c00 = s00.rgb;
  vec3 c10 = textureLod(s_image, p10, 0.0).rgb;
  vec3 c01 = textureLod(s_image, p01, 0.0).rgb;
  vec3 c11 = textureLod(s_image, p11, 0.0).rgb;

  // Cardinal outer taps for edge direction & adaptive sharpening
  vec3 cN  = textureLod(s_image, clamp(px + vec2( 0.0, -1.0), lo, hi), 0.0).rgb;
  vec3 cS  = textureLod(s_image, clamp(px + vec2( 0.0,  1.0), lo, hi), 0.0).rgb;
  vec3 cW  = textureLod(s_image, clamp(px + vec2(-1.0,  0.0), lo, hi), 0.0).rgb;
  vec3 cE  = textureLod(s_image, clamp(px + vec2( 1.0,  0.0), lo, hi), 0.0).rgb;

  float l00 = fastLuma(c00), l10 = fastLuma(c10);
  float l01 = fastLuma(c01), l11 = fastLuma(c11);
  float lN  = fastLuma(cN),  lS  = fastLuma(cS);
  float lW  = fastLuma(cW),  lE  = fastLuma(cE);

  // Local edge direction vector (perpendicular to gradient)
  float gx = (l10 + l11 - l00 - l01) * 0.5 + (lE - lW) * 0.25;
  float gy = (l01 + l11 - l00 - l10) * 0.5 + (lS - lN) * 0.25;
  float gLen2 = gx * gx + gy * gy;
  float edgeStrength = clamp(sqrt(gLen2) * 4.0, 0.0, 1.0);

  // Edge-directed anisotropic stretch: sharpen across edge, smooth along edge
  vec2 dir = (gLen2 > 1e-5) ? (vec2(gx, gy) * inversesqrt(gLen2)) : vec2(1.0, 0.0);
  float stretch = mix(1.0, 1.65, edgeStrength);

  vec2 d00 = vec2(0.0, 0.0) - f;
  vec2 d10 = vec2(1.0, 0.0) - f;
  vec2 d01 = vec2(0.0, 1.0) - f;
  vec2 d11 = vec2(1.0, 1.0) - f;

  float a00 = dot(d00, dir); float p2_00 = dot(d00, d00) + a00 * a00 * (stretch - 1.0);
  float a10 = dot(d10, dir); float p2_10 = dot(d10, d10) + a10 * a10 * (stretch - 1.0);
  float a01 = dot(d01, dir); float p2_01 = dot(d01, d01) + a01 * a01 * (stretch - 1.0);
  float a11 = dot(d11, dir); float p2_11 = dot(d11, d11) + a11 * a11 * (stretch - 1.0);

  float w00 = lanczosWeight(p2_00);
  float w10 = lanczosWeight(p2_10);
  float w01 = lanczosWeight(p2_01);
  float w11 = lanczosWeight(p2_11);
  float wSum = max(w00 + w10 + w01 + w11, 1e-4);
  vec3 recon = (c00 * w00 + c10 * w10 + c01 * w01 + c11 * w11) / wSum;

  // Anti-ringing clamp to 2x2 neighborhood bounds
  vec3 mn = min(min(c00, c10), min(c01, c11));
  vec3 mx = max(max(c00, c10), max(c01, c11));
  recon = clamp(recon, mn, mx);

  // Adaptive Contrast-Aware Sharpening (RCAS/SGSR-style)
  vec3 crossMin = min(min(cN, cS), min(cW, cE));
  vec3 crossMax = max(max(cN, cS), max(cW, cE));
  vec3 localMin = min(mn, crossMin);
  vec3 localMax = max(mx, crossMax);
  vec3 blur = (cN + cS + cW + cE) * 0.25;

  // Reduce sharpening on already-high-contrast edges to prevent shimmering/aliasing
  float lRange = max(fastLuma(localMax) - fastLuma(localMin), 0.001);
  float sharpAmp = mix(0.32, 0.14, clamp(lRange * 2.5, 0.0, 1.0));
  vec3 color = clamp(recon + (recon - blur) * sharpAmp, localMin, localMax);

  o_color = vec4(color, s00.a);

  if (s_gamma_bound) {
    o_color = vec4(
      texture(s_gamma, o_color.r).r,
      texture(s_gamma, o_color.g).g,
      texture(s_gamma, o_color.b).b,
      o_color.a);
  }
}
