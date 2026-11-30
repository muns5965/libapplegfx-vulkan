#version 450
// framebuffer-fetch blend: out = src + 0.5 * dst, dst read from input attachment 0 (the value the pass cleared it to)
layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput u_dst;
layout(location = 0) out vec4 o_color;
void main() {
    vec4 s = vec4(0.25, 0.5, 0.75, 1.0);
    o_color = s + subpassLoad(u_dst) * 0.5;
}
