#version 450
layout(location=0) in vec3 position;
layout(location=1) in vec2 uv;
layout(location=2) in uint color;
layout(location=3) in uint material;
layout(location=4) in float q;
layout(std140,binding=0) uniform Camera { vec4 sphere; vec4 viewportScale; };
layout(location=0) out vec3 stq;
layout(location=1) out vec4 tint;
layout(location=2) flat out uint textureId;

void main() {
    vec3 p = (position - sphere.xyz) / sphere.w;
    float right = dot(p, vec3(0.707107,-0.707107,0));
    float up = dot(p, vec3(-0.408248,-0.408248,0.816497));
    float toward = dot(p, vec3(0.577350));
    gl_Position = vec4(right * viewportScale.x, up * viewportScale.y, 0.5 - toward * 0.45, 1);
    if (viewportScale.z != 0.0) {
        // GS coordinates already include projection. Interpolate S,T,Q
        // in screen space and divide only at the fragment.
        vec2 xy = (position.xy + 0.5) * vec2(2.0/640.0, 2.0/448.0) - 1.0;
        gl_Position = vec4(xy.x, -xy.y, 1.0 - position.z / 65535.0, 1.0);
    }
    stq = vec3(uv * q, q);
    tint = vec4((uvec4(color) >> uvec4(0,8,16,24)) & 255u);
    textureId = material;
}
