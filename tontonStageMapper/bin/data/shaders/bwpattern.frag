// fragment shader
#version 150

uniform sampler2DRect tex0;

in vec2 texCoordVarying;

out vec4 outputColor;

#ifdef GL_ES
precision mediump float;
#endif

uniform float time;
uniform float bpm;
uniform vec2 resolution;

void main() {
  float lineWidth = 20.0;
  float frame = time * 60.0;
  float innerCircle = resolution.y / 5.0;
  vec2 p = abs(gl_FragCoord.xy + 1.0 - (resolution / 2.));
  float dist = (p.x + p.y) / 2.0;
  dist += mix(frame, -frame, step(innerCircle, length(p)));
  outputColor = mix(vec4(0), vec4(1), mod(floor(dist / lineWidth), 2.0));
}
