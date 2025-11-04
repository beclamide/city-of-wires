#version 450

layout(location = 0) in vec2 vUV;
layout(location = 1) in float vLifetime;

layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform SplashParams {
    mat4 viewProj;
    vec4 cameraPos;
    vec4 timeParams;
} params;

layout(set = 1, binding = 0) uniform sampler2D splashSpriteSheet;

void main() {
    // Sample sprite sheet
    vec4 sprite = texture(splashSpriteSheet, vUV);
    
    // Fade out as lifetime expires
    float alpha = sprite.a * (1.0 - smoothstep(0.0, 1.0, vLifetime));
    
    outColor = vec4(sprite.rgb, alpha);
}
