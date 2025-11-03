#version 450
#extension GL_ARB_separate_shader_objects : enable

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in vec3 fragColor;

layout(location = 0) out vec4 outColor;

layout(binding = 0) uniform sampler2D debugFontSampler;

// Push constant for time
layout(push_constant) uniform PushConsts {
    float time;
} pc;

// Scanline effect with CRT-style horizontal lines
float calculateScanlines(vec2 screenPos, float time) {
    float scanlineFrequency = 800.0; // Lines per unit
    float scanlineIntensity = 0.2;
    float scanline = sin(screenPos.y * scanlineFrequency) * 0.5 + 0.5;
    return 1.0 - scanline * scanlineIntensity;
}

void main() {
    float alpha = texture(debugFontSampler, fragTexCoord).r;
    vec3 color = fragColor * alpha;
    
    // Apply scanlines based on screen position
    // Use gl_FragCoord which gives pixel coordinates
    vec2 screenPos = gl_FragCoord.xy;
    float scanlines = calculateScanlines(screenPos, pc.time);
    color *= scanlines;
    
    outColor = vec4(color, alpha);
}
