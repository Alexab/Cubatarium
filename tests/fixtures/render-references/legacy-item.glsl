#version 330 core

in vec2 TexCoord;
out vec4 FragColor;

uniform sampler2D texture0;
uniform float uLightIntensity;

vec3 linearColor(vec3 color)
{
    return mix(color / 12.92, pow((color + 0.055) / 1.055, vec3(2.4)),
               step(vec3(0.04045), color));
}

vec3 displayColor(vec3 color)
{
    return mix(color * 12.92, 1.055 * pow(color, vec3(1.0 / 2.4)) - 0.055,
               step(vec3(0.0031308), color));
}

void main()
{
    vec4 texel = texture(texture0, TexCoord);
    vec3 lit = linearColor(texel.rgb) * max(uLightIntensity, 0.0);
    FragColor = vec4(displayColor(lit), texel.a);
}
