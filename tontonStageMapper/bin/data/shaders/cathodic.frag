#version 150

#ifdef GL_ES
precision highp float;
#endif

in vec2 varyingtexcoord;
uniform sampler2DRect texture0;
uniform float time;
uniform vec2 resolution;
uniform int screenId;

out vec4 outputColor;

void main()
{
    // Normalized pixel coordinates (from 0 to 1)
    vec2 uv = varyingtexcoord; //gl_FragCoord.xy/resolution.xy;
    
    float minphase = 0.01;
    
    //Noise
    float subnoise = sin(0.1 * time + 0.4 * screenId);
    float noise = 0.96 + 0.04 * sin(screenId + time * 10.0 + subnoise * 10.0) * cos(7.22 * screenId + screenId * 0.000001 * time);
    
    //Ondulate screen up and down
    float oscSpeed = .5+mod(screenId + 0.01 * time, 2)*.4*abs(cos(time*.05+screenId)) + .2*abs(sin(time*.02+.2)+.5);
    float amplitude = .5 * mod(screenId, 2); //.5 * (pow(1.-abs(sin(time*.05)),3.) + oscSpeed*.01);
    uv.y+=sin(1.01*screenId + time*oscSpeed)*amplitude;
    
    //Greyscale
    vec3 color = texture(texture0, uv).xyz;
    color *= noise;

    // Output to screen
    outputColor = vec4(color,1);
    
    // Border frame
    vec2 fragCord = abs(gl_FragCoord.xy*2.0-resolution.xy/1.0);
    float border = 20.0;
    float line = pow(fragCord.x/resolution.x,border)+pow((fragCord.y+(resolution.x-resolution.y))/resolution.x,border);
    float frame = max(min(line+minphase,1.0),0.0);
    outputColor -= vec4(frame);
}
