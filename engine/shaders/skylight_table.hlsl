// Single scattering in an effective eight-kilometre layer. Evaluate its curved optical
// path once per table texel. The distant ground meets the air through the same haze.
#define CONJURE_BUILD_SKY_TABLE
#include "skylight.hlsli"

CONJURE_IMAGE_FORMAT_RGBA16F
RWTexture2D<float4> gDestination : register(u0, space0);

float3 atmosphere(float angle, float h) {
    float sunHeight = gSky[1].w;
    float air = gSky[3].x;
    float haze = gSky[3].y;
    float ozone = gSky[3].z;
    float curvature = 16.0 / gSky[3].w;
    float sine = sin(clamp(h, 0.0, 0.5 * SKY_PI));
    float column = 2.0 / (sqrt(sine * sine + curvature) + sine);
    float3 rayleigh = air * float3(0.035, 0.103, 0.220);
    float mie = 0.012 * haze;
    float3 scatter = rayleigh + mie;
    float3 extinction = scatter + ozone * float3(0.006, 0.016, 0.001);
    float3 transmission = exp(-column * extinction);
    float cosine = cos(angle);
    float phase = 0.75 * (1.0 + cosine * cosine);
    // Normalised Henyey-Greenstein lobe. Increasing haze widens the circumsolar glow.
    float g = 0.9 / (1.0 + 0.12 * haze);
    float lobe = (1.0 - g * g) * pow(max(0.001, 1.0 + g * g - 2.0 * g * cosine), -1.5);
    float3 integral = (1.0 - transmission) / max(extinction, 0.00001);
    float3 scattered = integral * (phase * rayleigh + lobe * mie) / (4.0 * SKY_PI);

    // At twilight the upper atmosphere still sees daylight, while long paths near the
    // sun take on the transmitted colour. A smooth fade completes at twelve degrees below.
    float daylight = smoothstep(-0.20944, 0.045, sunHeight);
    float highAir = smoothstep(-0.02, 0.65, h);
    float sunset = (1.0 - smoothstep(0.0, 0.30, sunHeight)) * (1.0 - highAir);
    float3 overhead = gSky[1].rgb * exp(-ozone * sunset * float3(0.40, 0.65, 0.02));
    float3 horizon = gSky[2].rgb * float3(1.7, 1.35, 1.0);
    float3 incident = lerp(overhead, horizon, sunset * (0.42 + 0.54 * saturate(cosine)));
    float3 sky = scattered * incident * daylight;
    float3 night = gSky[5].rgb * (1.0 - smoothstep(-0.20944, 0.035, sunHeight));
    sky += night * (1.4 - 0.8 * highAir);
    float3 groundLight = gSky[2].rgb * sin(clamp(sunHeight, 0.0, 0.5 * SKY_PI)) / SKY_PI;
    float3 ground = gSky[4].rgb * (groundLight + incident * daylight * 0.045 + night);
    return lerp(ground, sky, smoothstep(-0.105, 0.012, h));
}

[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    uint width;
    uint height;
    gDestination.GetDimensions(width, height);
    float2 uv = (float2(id.xy) + 0.5) / float2(width, height);
    float y = uv.y * 2.0 - 1.0;
    float3 radiance = atmosphere(uv.x * SKY_PI, y * abs(y) * SKY_PI);
    gDestination[id.xy] = float4(clamp(radiance, 0.0, 65504.0), 1.0);
}
