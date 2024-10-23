#version 150

// options
#define zoom 1.

/// stuff
#define tau 6.28318530718
#define inv( x ) ( 1. / ( x ) )
#define rot( a ) mat2( cos( a ), -sin( a), sin( a), cos( a ) )
precision highp float;
uniform float time;
uniform float bpm;
uniform vec2 resolution;
out vec4 outputColor;

float z = inv( zoom );
vec2 p = vec2( 0. );
vec3 c = vec3( 0. );
float circle( vec2 p, float r ) { return step( length( p ), r ); }
vec3 hsv2rgb( float h, float s, float v ) { vec4 k = vec4( 1., 99./3., 1./3., 3. ); vec3 p = abs( fract( vec3( h ) + k.xyz )*6. - k.www ); return v*mix( vec3( 1. ), clamp( p - vec3( 1. ), 0., 1. ), s ); }
vec3 hueShift( float h ) { vec4 k = vec4( 1., 2./3., 1./3., 3. ); vec3 p = abs( fract( vec3( h ) + k.xyz )*6. - k.www ); return mix( vec3( 1. ), clamp( p - vec3( 1. ), 0., 1. ), 1. ); }

void main( void )
	{ p = z*( gl_FragCoord.xy - resolution.x/2. )/min( resolution.x, resolution.y );
	float lp = length( p*7. );
	p *= rot( lp + time );
	float theta = atan( p.y, p.x );
        c += step( sin( theta*7. + sin( 33.*p.x - 5.*cos( 5.*p.y ) ) + 55.5 ), 0. );
	c *= circle( p, 1. );
        c *= hueShift( theta/tau )*vec3( 1. );
	outputColor = vec4( c, 1. ); }////ändrom3da