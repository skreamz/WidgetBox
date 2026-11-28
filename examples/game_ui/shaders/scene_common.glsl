// Shared by the example's scene shaders (include-only: not a stage in WB_EXAMPLE_SHADERS).
// Colour contract: vertex colours, tints and the terminal texture are sRGB-encoded, like the UI's.
// Lambert lighting (ambient 0.35) runs in linear space and the result is sRGB-encoded before
// writing, so the scene matches the UI on a UNORM target.

// 160 bytes, std140. lightDir.xyz is the direction the light travels (unit length).
struct SceneUniforms {
    mat4 viewProj;
    mat4 model;
    vec4 tint;
    vec4 lightDir;
};

const float kAmbient = 0.35;

vec3 srgbToLinear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045)));
}

vec3 linearToSrgb(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, greaterThan(c, vec3(0.0031308)));
}

// Lambert term in [kAmbient, 1] for a world-space unit normal.
float sceneLight(vec3 worldNormal, vec3 lightDir) {
    return kAmbient + (1.0 - kAmbient) * max(dot(worldNormal, -lightDir), 0.0);
}

// Final colour: sRGB-encoded albedo lit by `light`.
vec4 sceneShade(vec4 albedoSrgb, float light) {
    return vec4(linearToSrgb(srgbToLinear(albedoSrgb.rgb) * light), albedoSrgb.a);
}
