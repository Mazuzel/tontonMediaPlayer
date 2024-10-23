// fragment shader
#version 150

#ifdef GL_ES
precision highp float;
#endif

uniform float time;
uniform float bpm;
uniform vec2 resolution;

out vec4 outputColor;

void main() {
  float lineWidth = 8.0;
  float frame = time * 60.0;
  float innerCircle = resolution.y / 5.0;
  vec2 p = abs(gl_FragCoord.xy + 1.0 - (resolution / 2.));
  float dist = (p.x + p.y) / 2.0;
  dist += mix(frame, -frame, step(innerCircle, length(p)));
  outputColor = mix(vec4(1.0, 0.2, 0.2, 1.0), vec4(0.0, 0.0, 0.3, 1.0), mod(floor(dist / lineWidth), 2.0));
}
