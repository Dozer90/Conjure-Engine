// The game UI's SDF text coverage (docs/design/19_ui_system.md 13.3), the one expression ui.hlsl evaluates and the
// CPU rasteriser of the UI goldens evaluates in fixed point. tests/renderer/test_ui_coverage_reference.cpp compiles
// this file natively through tests/renderer/hlsl_shim.h and holds it to that rasteriser on every build.
//
// A texel of an SDF page stores the bake's signed distance as FreeType's sdf module writes it: byte 128 on the edge,
// higher bytes inside the glyph, lower outside, the bake's spread in 128 steps. 'distanceByte' is the page sampled
// bilinearly in bytes (0 to 255, not rounded: the R8 sample times 255, so the edge is 128/255, not 0.5). The CPU
// computes 'edgeGain' once per text effect at paint, spreadPx * pxPerBakePx / (128 * softness), so the coverage is a
// linear ramp 'softness' target pixels wide centred on the edge, with no derivative and no smoothstep.

#ifndef CONJURE_UI_COVERAGE_HLSLI
#define CONJURE_UI_COVERAGE_HLSLI

// The byte value an SDF page holds on a glyph's edge.
static const float CONJURE_UI_SDF_EDGE_BYTE = 128.0;

// The coverage of an SDF_TEXT fill at a distance sample: saturate(0.5 + (s - 128) * edgeGain).
float ui_sdf_coverage(float distanceByte, float edgeGain) {
    return saturate(0.5 + (distanceByte - CONJURE_UI_SDF_EDGE_BYTE) * edgeGain);
}

#endif // CONJURE_UI_COVERAGE_HLSLI
