#version 450

layout(location = 0) in vec2 inPos;  // -1 to 1 quad position
layout(location = 1) in float inSheetIndex;  // Which sheet (0-11)

layout(set = 0, binding = 0) uniform RainSheetParams {
    mat4 viewProj;
    vec4 cameraPos;
    vec4 sheetParams;     // x = sheet distance, y = sheet width, z = scroll speed, w = time
    vec4 fadeParams;     // x = near fade start, y = near fade end, z = far fade start, w = far fade end
    vec4 renderParams;    // x = alpha, yzw = reserved
} params;

layout(location = 0) out vec2 vUV;
layout(location = 1) out float vDistance;
layout(location = 2) out float vFade;
layout(location = 3) out float vLocalY; // 0 at bottom, 1 at top (stable, not scrolled)

void main() {
    float sheetIdx = inSheetIndex;
    float angle = sheetIdx / 12.0 * 6.28318; // 2 * PI
    
    // Place sheets in ring around camera
    float radius = params.sheetParams.x;
    // Center should be at camera XZ plus ring offset, Y exactly camera Y
    vec3 center = vec3(
        params.cameraPos.x + cos(angle) * radius,
        params.cameraPos.y,
        params.cameraPos.z + sin(angle) * radius
    );
    
    // Large vertical quad facing the camera around Y (billboard about up axis)
    float width = params.sheetParams.y;
    float height = 120.0; // Match volume height
    
    // Build a camera-facing basis at the sheet center (keep vertical)
    vec3 up = vec3(0.0, 1.0, 0.0);
    vec3 toCam = params.cameraPos.xyz - center;
    toCam.y = 0.0;
    float lenXZ = length(toCam);
    vec3 forward = lenXZ > 1e-4 ? normalize(toCam) : vec3(0.0, 0.0, 1.0);
    vec3 right = normalize(cross(up, forward));
    
    vec3 worldPos = center + right * (inPos.x * width * 0.5) + up * (inPos.y * height * 0.5);
    
    // UV for scrolling texture (wrap vertically so sheets don't "run out")
    float scroll = params.sheetParams.z * params.sheetParams.w;
    vUV = vec2(inPos.x * 0.5 + 0.5, fract(inPos.y * 0.5 + 0.5 + scroll));
    // Stable local Y for vertical edge fade (independent of scroll)
    vLocalY = inPos.y * 0.5 + 0.5;
    
    // Distance from camera for fade calculation (use sheet center distance for stable fade)
    vec3 toCamera = center - params.cameraPos.xyz;
    vDistance = length(toCamera);
    
    // Fade calculation
    float nearFade = smoothstep(params.fadeParams.x, params.fadeParams.y, vDistance);
    float farFade = 1.0 - smoothstep(params.fadeParams.z, params.fadeParams.w, vDistance);
    vFade = nearFade * farFade;
    
    gl_Position = params.viewProj * vec4(worldPos, 1.0);
}
