#version 450
layout(location=0) out vec4 outColor;
layout(location=0) in vec2 storeUv;
layout(set=0,binding=0,std430) readonly buffer AppControls { uint words[]; } ui;
const ivec2 extent = ivec2(1920,1080);

vec3 readPixel(ivec2 position) {
    ivec2 p = clamp(position,ivec2(0),extent-1);
    uint offset = uint(p.y*extent.x + p.x)*3u;
    uint word = 0x40000u + offset/4u;
    uint shift = 8u*(offset%4u);
    uint rgb = ui.words[word] >> shift;
    if (shift > 8u) rgb |= ui.words[word+1u] << (32u-shift);
    return unpackUnorm4x8(rgb).rgb;
}

void main() {
    vec2 sampleAt = clamp(storeUv,0.0,1.0)*vec2(extent) - 0.5;
    ivec2 base = ivec2(floor(sampleAt));
    vec2 f = fract(sampleAt);
    vec3 top = mix(readPixel(base), readPixel(base+ivec2(1,0)), f.x);
    vec3 bottom = mix(readPixel(base+ivec2(0,1)), readPixel(base+ivec2(1,1)), f.x);
    outColor = vec4(mix(top,bottom,f.y),1.0);
}
