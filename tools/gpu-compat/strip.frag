#version 450
// fetch.frag with its framebuffer-fetch read replaced by the constant 0 (what the library's fetch-strip variant does to a module); no input attachment left
layout(location=0) out vec4 o;
void main(){ vec4 c = vec4(0.0); o = vec4(c.r+0.125, c.g, c.b, c.a); }
