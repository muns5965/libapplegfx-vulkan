#version 450
// vertex buffer path: per-vertex position (NDC), per-instance offset (NDC) + colour
layout(location=0) in vec2 pos;
layout(location=1) in vec2 off;
layout(location=2) in vec4 col;
layout(location=0) flat out vec4 vcol;
void main(){ vcol = col; gl_Position = vec4(pos+off,0,1); }
