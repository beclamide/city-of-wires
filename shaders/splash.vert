#version 450

layout(location = 0) in vec2 inUV;

layout(set = 0, binding = 0) uniform SplashParams {
    mat4 viewProj;
    vec4 cameraPos;
    vec4 timeParams;  // x = time, y = spriteSize, z = sheetWidth, w = sheetHeight
} params;

struct SplashSprite {
    vec3 position;
    float frame;
    vec2 scale;
    float lifetime;
    float maxLifetime;
};

layout(set = 0, binding = 1) readonly buffer SplashSprites {
    SplashSprite splashes[];
} splashSprites;

layout(location = 0) out vec2 vUV;
layout(location = 1) out float vLifetime;

void main() {
    uint splashIdx = uint(gl_InstanceIndex);
    if (splashIdx >= splashSprites.splashes.length()) {
        gl_Position = vec4(0.0);
        return;
    }
    
    vec3 pos = splashSprites.splashes[splashIdx].position;
    vec2 scale = splashSprites.splashes[splashIdx].scale;
    float frame = splashSprites.splashes[splashIdx].frame;
    float lifetime = splashSprites.splashes[splashIdx].lifetime;
    float maxLifetime = splashSprites.splashes[splashIdx].maxLifetime;
    
    // Build billboard quad
    vec3 toCamera = normalize(params.cameraPos.xyz - pos);
    vec3 right = normalize(cross(toCamera, vec3(0, 1, 0)));
    vec3 up = cross(right, toCamera);
    
    // Scale quad
    vec3 quadPos = pos;
    quadPos += right * (inUV.x - 0.5) * scale.x;
    quadPos += up * (inUV.y - 0.5) * scale.y;
    
    gl_Position = params.viewProj * vec4(quadPos, 1.0);
    
    // Compute sprite sheet UV
    float sheetWidth = params.timeParams.z;
    float sheetHeight = params.timeParams.w;
    float frameX = mod(frame, sheetWidth);
    float frameY = floor(frame / sheetWidth);
    vec2 frameUV = vec2(frameX / sheetWidth, frameY / sheetHeight);
    vec2 frameSize = vec2(1.0 / sheetWidth, 1.0 / sheetHeight);
    
    vUV = frameUV + inUV * frameSize;
    vLifetime = lifetime / max(maxLifetime, 0.001);
}
