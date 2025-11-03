#version 450

layout(location=0) in vec3 vColor;
layout(location=1) in float vIntensity;
layout(location=2) in vec3 vWorldPos;
layout(location=3) in vec2 vUV;
layout(location=4) flat in int vTexIndex;
layout(set=0, binding=2) uniform sampler2DArray neonTex;

layout(location=0) out vec4 outColor;

layout(set=0, binding=0) uniform UBO {
    mat4 model;
    mat4 view;
    mat4 proj;
    vec3 cameraPos;
    float time;
    vec3 fogColor;
    float fogDensity;
    vec3 skyLightDir;
    float skyLightIntensity;
} ubo;

float calculateBloom(vec3 worldPos, vec3 cameraPos) {
    float distance = length(worldPos - cameraPos);
    // Reduce bloom effect - make it more subtle and distance-based
    float bloomFactor = 1.0 / (1.0 + distance * 0.05);
    return min(bloomFactor, 1.2); // Cap maximum bloom
}

float calculatePulse(float time) {
    return 0.9 + 0.1 * sin(time * 2.0); // More subtle pulsing
}

// Scanline effect with CRT-style horizontal lines
float calculateScanlines(vec2 uv, float time) {
    float scanlineFrequency = 600.0; // Lines per unit
    float scanlineIntensity = 0.15;
    float scanline = sin(uv.y * scanlineFrequency) * 0.5 + 0.5;
    return 1.0 - scanline * scanlineIntensity;
}

// Flicker effect simulating CRT instability
float calculateFlicker(float time) {
    float flickerSpeed = 8.0 + sin(time * 0.3) * 3.0; // Varying flicker speed
    float flickerIntensity = 0.08 + sin(time * 0.7) * 0.02; // Varying intensity
    float flicker = sin(time * flickerSpeed) * flickerIntensity;
    
    // Occasional larger flicker (power fluctuations)
    float majorFlicker = step(0.98, fract(time * 0.1)) * 0.3;
    
    return 1.0 - flicker - majorFlicker;
}

// Tracking issues - color channel misalignment
vec3 calculateTracking(vec2 uv, float time) {
    float trackingAmount = 0.003; // Horizontal offset
    
    // Each channel drifts independently
    float redDrift = sin(time * 0.4 + uv.y * 10.0) * trackingAmount;
    float greenDrift = sin(time * 0.35 + uv.y * 12.0) * trackingAmount;
    float blueDrift = sin(time * 0.45 + uv.y * 15.0) * trackingAmount;
    
    return vec3(redDrift, greenDrift, blueDrift);
}

void main() {
    // Sample the neon texture array using vUV and vTexIndex
    int idx = max(0, vTexIndex);
    vec2 uv = clamp(vUV, 0.0, 1.0);
    vec4 tex = texture(neonTex, vec3(uv, float(idx)));

    // Base color from vertex, modulated by intensity and texture
    float pulse = calculatePulse(ubo.time);
    vec3 base = vColor * vIntensity * pulse;
    
    // Apply tracking issues to texture sampling
    vec3 tracking = calculateTracking(uv, ubo.time);
    vec2 uvRed = clamp(uv + vec2(tracking.r, 0.0), 0.0, 1.0);
    vec2 uvGreen = clamp(uv + vec2(tracking.g, 0.0), 0.0, 1.0);
    vec2 uvBlue = clamp(uv + vec2(tracking.b, 0.0), 0.0, 1.0);
    
    float texR = texture(neonTex, vec3(uvRed, float(idx))).r;
    float texG = texture(neonTex, vec3(uvGreen, float(idx))).g;
    float texB = texture(neonTex, vec3(uvBlue, float(idx))).b;
    vec3 texCorrected = vec3(texR, texG, texB);
    
    vec3 color = base * texCorrected;
    
    // Apply scanlines
    float scanlines = calculateScanlines(uv, ubo.time);
    color *= scanlines;
    
    // Apply flicker
    float flicker = calculateFlicker(ubo.time);
    color *= flicker;

    // Alpha from texture with slight distance falloff
    float distance = length(vWorldPos - ubo.cameraPos);
    float distanceAlpha = 1.0 / (1.0 + distance * 0.02);
    float alpha = tex.a * distanceAlpha;

    outColor = vec4(color, alpha);
}
