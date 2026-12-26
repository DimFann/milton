#version 450
#extension GL_GOOGLE_include_directive : require
#include "edge.glsl"

// SDL GPU renderer's textured vertex layout.
layout(location=0) in vec4 tint;
layout(location=1) in vec2 uv;
layout(set=2,binding=0) uniform sampler2D source;
layout(location=0) out vec4 color;
void main() {
    color=tint*smoothCanvas(source,uv);
}
