#version 450

layout(location = 0) in vec2 inPos;
layout(location = 1) in vec2 inUV;
layout(location = 2) in vec4 inColor;

layout(location = 0) out vec2 vUV;
layout(location = 1) out vec4 vColor;

layout(push_constant) uniform Push {
    vec2 screen;
} pc;

void main()
{
    vUV = inUV;
    vColor = inColor;
    vec2 ndc = vec2((inPos.x / pc.screen.x) * 2.0 - 1.0,
                    (inPos.y / pc.screen.y) * 2.0 - 1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
}
