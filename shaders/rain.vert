#version 450

layout(location = 0) in vec2 inUV;

layout(set = 0, binding = 0) uniform RainRenderParams {
    mat4 viewProj;
    mat4 view;
    vec4 cameraPos;
    vec4 volumeSize;      // xyz = half extents, w = shutter time
    vec4 rainParams;      // x = drop width, y = min streak length, z = max streak length, w = intensity
} params;

struct RainParticle {
    vec3 position;
    float seed;
    vec3 velocity;
    float lifetime;
};

layout(set = 0, binding = 1) readonly buffer RainParticles {
    RainParticle particles[];
} rainParticles;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec3 vVelocity;
layout(location = 2) out float vAlpha;
layout(location = 3) out vec2 vStreakUV;

void main() {
    uint particleIdx = uint(gl_InstanceIndex);
    
    // Treat particle positions as camera-relative; convert to world-space here
    vec3 pos = params.cameraPos.xyz + rainParticles.particles[particleIdx].position;
    vec3 vel = rainParticles.particles[particleIdx].velocity;
    
    // Compute in world space
    
    // Calculate streak length based on velocity magnitude and shutter time
    float velMag = length(vel);
    float shutterTime = params.volumeSize.w;
    float streakLen = clamp(velMag * shutterTime, params.rainParams.y, params.rainParams.z);
    
    // Build billboard quad aligned with velocity direction
    vec3 viewDir = normalize(params.cameraPos.xyz - pos);
    vec3 velDir = normalize(vel);
    
    // Perpendicular direction in view space
    vec3 right = cross(velDir, viewDir);
    if (dot(right, right) < 1e-6) {
        right = cross(velDir, vec3(0.0, 1.0, 0.0));
    }
    right = normalize(right);
    
    // Stretch along velocity direction (debug: ensure presence)
    vec3 dir = normalize(vel);
    streakLen = max(streakLen, 0.5);
    vec3 a = pos - dir * streakLen * 0.5;
    vec3 b = pos + dir * streakLen * 0.5;
    
    // Blend between endpoints based on UV.y (0 = a, 1 = b)
    vec3 quadPos = mix(a, b, inUV.y);
    
    // Expand perpendicular to velocity (billboard width)
    float width = params.rainParams.x * 3.0; // temporarily wider for visibility
    quadPos += right * (inUV.x - 0.5) * width;
    
    // Transform to clip space
    gl_Position = params.viewProj * vec4(quadPos, 1.0);
    
    // Pass to fragment shader
    vWorldPos = quadPos;
    vVelocity = vel;
    vAlpha = params.rainParams.w;
    
    // Compute streak UV based on quad position
    // UV.y goes along the streak (0 = top, 1 = bottom)
    // UV.x goes across the streak (0 = left, 1 = right)
    vStreakUV = inUV;
}
