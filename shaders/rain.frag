#version 450

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vVelocity;
layout(location = 2) in float vAlpha;
layout(location = 3) in vec2 vStreakUV;

layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform RainRenderParams {
    mat4 viewProj;
    mat4 view;
    vec4 cameraPos;
    vec4 volumeSize;      // xyz = half extents, w = screen width (for depth sampling)
    vec4 rainParams;      // x = drop width, y = min streak length, z = max streak length, w = intensity
    vec4 screenParams;   // x = screen width, y = screen height, z = unused, w = unused
} params;

layout(set = 1, binding = 0) uniform sampler3D froxelDensity;
layout(set = 1, binding = 1) uniform sampler2D depthTexture;
layout(set = 1, binding = 2) uniform sampler2D raindropStreakTexture;

layout(set = 1, binding = 3) uniform RainFogParams {
    vec4 fogColor;        // xyz = fog color, w = fog intensity scale
    vec4 fogParams;       // x = near, y = far, z = soft particle scale, w = depth fade distance
} fogParams;

void main() {
    // Sample raindrop streak texture using UV from vertex shader
    vec2 screenUV = gl_FragCoord.xy / params.screenParams.xy;
    
    // Sample streak texture - vStreakUV.y goes along the streak, vStreakUV.x across
    vec4 streakSample = vec4(1.0); // temporary solid for visibility
    
    // Use texture alpha, modulated by intensity
    float streakAlpha = streakSample.a * vAlpha;
    
    // Soft particle fade against depth (temporarily disabled for visibility)
    float softAlpha = 1.0;
    
    // Temporarily bypass volumetric tint for visibility
    vec3 rainColor = vec3(0.9, 0.95, 1.0);
    
    // Anisotropic highlight from light direction
    vec3 viewDir = normalize(params.cameraPos.xyz - vWorldPos);
    vec3 lightDir = normalize(vec3(0.3, -0.6, 0.4)); // Sky light direction
    float highlight = pow(max(dot(normalize(lightDir), viewDir), 0.0), 64.0);
    rainColor += highlight * 0.3;
    
    // Final alpha with soft particle and streak falloff
    float finalAlpha = 0.9;
    
    outColor = vec4(rainColor, finalAlpha);
}
