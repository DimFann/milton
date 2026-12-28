// Use the same FXAA search as the GL canvas. Carry UV in the two
// non-luma channels so the final lookup can filter alpha as well as RGB.
int contrastChannel;
vec4 edgeSample(sampler2D image,vec2 uv) {
    return vec4(uv.x,textureLod(image,uv,0.)[contrastChannel],uv.y,1.);
}
#define texture(s,v) edgeSample(s,v)
#include "../../../third_party/Fxaa3_11.f.glsl"
#undef texture

vec4 sampleStraight(sampler2D image,vec2 at) {
    vec4 result=textureLod(image,at,0.);
    if (result.a>=1. || result.a<=0.) return result;
    // Canvas storage uses straight alpha. Filter the footprint in
    // premultiplied space so a cut next to transparent black stays bright.
    ivec2 size=textureSize(image,0);
    vec2 p=at*vec2(size)-0.5;
    vec4 sum=vec4(0);
    for (int j=0;j<4;++j) {
        ivec2 corner=ivec2(j&1,j>>1);
        vec2 weight=1.-abs(fract(p)-vec2(corner));
        vec4 tap=texelFetch(image,clamp(ivec2(floor(p))+corner,ivec2(0),size-1),0);
        sum+=vec4(tap.rgb,1.)*(tap.a*weight.x*weight.y);
    }
    return sum.a>0. ? vec4(sum.rgb/sum.a,sum.a) : vec4(0);
}

vec4 smoothCanvas(sampler2D image,vec2 uv) {
    vec2 stepUV=1./vec2(textureSize(image,0));
    vec4 center=textureLod(image,uv,0.);
    vec4 a=textureLod(image,uv+vec2(stepUV.x,0),0.);
    vec4 b=textureLod(image,uv-vec2(stepUV.x,0),0.);
    vec4 c=textureLod(image,uv+vec2(0,stepUV.y),0.);
    vec4 d=textureLod(image,uv-vec2(0,stepUV.y),0.);
    vec4 high=max(center,max(max(a,b),max(c,d)));
    vec4 low=min(center,min(min(a,b),min(c,d)));
    vec4 delta=high-low;
    // Green is the GL proxy for luma. Red/blue-only transitions and
    // transparent cuts need a channel that actually changes at the edge.
    contrastChannel=1;
    if (delta.g<max(0.0312,high.g*0.063)) {
        contrastChannel=delta.r>delta.b ? 0 : 2;
        if (delta.a>delta[contrastChannel]) contrastChannel=3;
        if (delta[contrastChannel]<0.0312) return center;
    }
    // A broad gradient can exceed the contrast threshold. Only smooth
    // abrupt steps, where the slope changes across this pixel.
    vec4 curvature=max(abs(a+b-2.*center),abs(c+d-2.*center));
    if (curvature[contrastChannel]<max(0.0312,0.12*delta[contrastChannel])) return center;
    vec4 z=vec4(0);
    vec2 at=FxaaPixelShader(uv,z,image,image,image,stepUV,z,z,z,
                            0.25,0.063,0.0312,0.,0.,0.,z).xz;
    return sampleStraight(image,at);
}
