// fragment shader
#version 150

#ifdef GL_ES
precision mediump float;
#endif

#extension GL_OES_standard_derivatives : enable

uniform float time;
uniform float bpm;
uniform vec2 resolution;

out vec4 outputColor;

// Noise Wave


vec3 permute(vec3 x) { return mod(((x*34.0)+1.0)*x, 289.0); }
float noise(vec2 v){
  const vec4 C = vec4(0.211324865405187, 0.366025403784439,
           -0.577350269189626, 0.024390243902439);
  vec2 i  = floor(v + dot(v, C.yy) );
  vec2 x0 = v -   i + dot(i, C.xx);
  vec2 i1;
  i1 = (x0.x > x0.y) ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
  vec4 x12 = x0.xyxy + C.xxzz;
  x12.xy -= i1;
  i = mod(i, 289.0);
  vec3 p = permute( permute( i.y + vec3(0.0, i1.y, 1.0 ))
  + i.x + vec3(0.0, i1.x, 1.0 ));
  vec3 m = max(0.5 - vec3(dot(x0,x0), dot(x12.xy,x12.xy),
    dot(x12.zw,x12.zw)), 0.0);
  m = m*m ;
  m = m*m ;
  vec3 x = 2.0 * fract(p * C.www) - 1.0;
  vec3 h = abs(x) - 0.5;
  vec3 ox = floor(x + 0.5);
  vec3 a0 = x - ox;
  m *= 1.79284291400159 - 0.85373472095314 * ( a0*a0 + h*h );
  vec3 g;
  g.x  = a0.x  * x0.x  + h.x  * x0.y;
  g.yz = a0.yz * x12.xz + h.yz * x12.yw;
  return 130.0 * dot(m, g);}





void main() {
	float period = 60.0 / bpm;
	int div = int(time / period);
	float tMod = time - div * period;
	float pulse = 0.5*(0.5 + cos(3.14*tMod/period));
	
	float cMod = mod(div, 4);
	
	float r = pulse * (0.5 + 0.5 * cos(3.14 * (cMod) / 4.0));
	float g = pulse * (0.5 + 0.5 * cos(3.14 * (cMod + 1.5) / 4.0));
	float b = pulse * (0.5 + 0.5 * cos(3.14 * (cMod + 2.3) / 4.0));

	vec2 uv = (gl_FragCoord.xy/resolution.xy);
	uv.x*=resolution.x/resolution.y;
	
	vec3 c = vec3(0.);
	float n = noise(vec2(uv.x-time,uv.y)*2.)*.05;
	
	if(uv.y <= .5 + n && uv.y >= .48 + n){
		c = vec3(1.);
	}
	else if (uv.y > .5 + n){
		c = vec3(0.8 + 0.2*r,.2,0.6);
	}
	else{
		c = vec3(0.1,0.3*g,0.8 + 0.2*b);
	}
	
	outputColor = vec4(c,1.);

}