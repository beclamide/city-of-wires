#version 450

layout(location = 0) in vec2 vUV;
layout(location = 1) in float vDistance;
layout(location = 2) in float vFade;
layout(location = 3) in float vLocalY; // stable local vertical coordinate

layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform RainSheetParams {
    mat4 viewProj;
    vec4 cameraPos;
    vec4 sheetParams;
    vec4 fadeParams;
    vec4 renderParams;    // x = alpha, yzw = reserved
} params;

layout(set = 1, binding = 0) uniform sampler3D froxelDensity;
layout(set = 1, binding = 1) uniform sampler2D rainSheetTexture;

layout(set = 1, binding = 2) uniform RainFogParams {
    vec4 fogColor;
    vec4 fogParams;
} fogParams;

void main() {
    // Sample tiled rain sheet texture
    vec2 tiledUV = vUV * vec2(1.0, 4.0); // Tile vertically
    vec4 streak = texture(rainSheetTexture, tiledUV);
    
    // Modulate by froxel density for fog sync
    // Reconstruct world position from depth (simplified - use distance-based approximation)
    vec3 worldPosEst = params.cameraPos.xyz + normalize(gl_FragCoord.xyz - params.cameraPos.xyz) * vDistance;
    vec3 localPos = (worldPosEst - params.cameraPos.xyz) / 4.0;
    vec3 froxelCoord = (localPos / vec3(160.0, 96.0, 160.0) + 0.5);
    froxelCoord = clamp(froxelCoord, 0.0, 1.0);
    
    float fogDensity = texture(froxelDensity, froxelCoord).r;
    
    // Tint by fog
    vec3 color = mix(vec3(1.0), fogParams.fogColor.rgb, fogDensity * fogParams.fogColor.w);
    
    // Vertical edge fade (soft fade at top and bottom)
    float edge = 0.12; // 12% feather
    float vTop = smoothstep(0.0, edge, vLocalY);
    float vBottom = 1.0 - smoothstep(1.0 - edge, 1.0, vLocalY);
    float vEdgeFade = vTop * vBottom;
    
    // Apply distance fade and opacity with vertical edge fade
    float alpha = streak.a * vFade * vEdgeFade * params.renderParams.x; // Alpha from config
    
    outColor = vec4(color * streak.rgb, alpha);
}
