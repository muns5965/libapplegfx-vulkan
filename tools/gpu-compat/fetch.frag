#version 450
layout(input_attachment_index=0,set=0,binding=0) uniform subpassInput prev;
layout(location=0) out vec4 o;
void main(){ vec4 c = subpassLoad(prev); o = vec4(c.r+0.125, c.g, c.b, c.a); }
