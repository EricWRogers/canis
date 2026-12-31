#pragma once
// Light in living skin: how it spreads below the surface, warms shadow edges and folds, and shines on oil and water.
// Pure functions in linear light, used by the engine's renderers and by asset previews. The WGSL twin is
// tools/webgpu/Tissue.wgsl.inl. Keep both alike.
namespace Canis
{
    inline constexpr const char *TissueLightingGLSL = R"glsl(
// How far each colour travels below the skin, as an angle on the lit form. Melanin takes most of it up.
vec3 CanisTissueReach(vec3 base,float depth){
    float pale=smoothstep(.015,.42,dot(base,vec3(.2126,.7152,.0722)));
    return depth*vec3(.34,.135,.075)*mix(.55,1.,pale);
}
// A cosine whose corner at the terminator is rounded, never cut. Full light keeps its brightness.
vec3 CanisTissueOnset(vec3 x,vec3 reach){
    return (x+sqrt(x*x+reach*reach))/(1.+sqrt(1.+reach*reach));
}
// Red light leaks past a shadow's edge from the lit side.
vec3 CanisTissueShadow(float seen,vec3 reach){
    return seen+min(2.4*reach,vec3(.95))*seen*(1.-seen);
}
// Skin that shades itself lights itself too. Every further bounce is redder, so folds and pressed skin turn warm.
vec3 CanisTissueFold(float open,vec3 base,float flush){
    vec3 again=min(base*vec3(1.15,.95,.9),vec3(.92));
    return mix(vec3(open),open/(1.-again*(1.-open)),flush);
}
float CanisTissueLobe(float nl,float nv,float nh,float hv,float rough,float f0){
    float a=rough*rough,k=.5*a+.0001,d=nh*nh*(a*a-1.)+1.;
    float shape=min(.25*a*a/max(3.141593*d*d*(nv*(1.-k)+k)*(nl*(1.-k)+k),1.e-6),24.);
    return (f0+(1.-f0)*pow(1.-clamp(hv,0.,1.),5.))*shape*nl;
}
// Two layers of skin, then sebum, then water. Finish holds pores, oil and water.
// Variance is the slope of pores too small to draw, which widens the shine instead of dropping it.
float CanisTissueShine(vec3 n,vec3 film,vec3 l,vec3 v,float rough,float variance,vec3 finish){
    vec3 h=normalize(l+v);
    float hv=dot(h,v),nv=max(dot(n,v),.001),nl=max(dot(n,l),0.),nh=max(dot(n,h),0.);
    float wide=sqrt(sqrt(min(1.,rough*rough*rough*rough+variance)));
    float slick=mix(.62,.40,finish.y);
    slick=sqrt(sqrt(min(1.,slick*slick*slick*slick+variance*.6)));
    float shine=.78*CanisTissueLobe(nl,nv,nh,hv,wide,.028);
    shine+=(.16+.55*finish.y)*CanisTissueLobe(nl,nv,nh,hv,slick,.031);
    if(finish.z>0.)
        shine+=finish.z*CanisTissueLobe(max(dot(film,l),0.),max(dot(film,v),.001),max(dot(film,h),0.),hv,.23,.022);
    return shine;
}
// Wet skin lets more light in and gives less back.
vec3 CanisTissueWet(vec3 base,float water){return pow(base,vec3(1.+.22*water));}
)glsl";
    // Expanded by Shader::CompileSource at [CANIS SKIN LIGHTING], for material shaders that light people.
    inline constexpr const char *TissueSurfaceGLSL = R"glsl(
uniform bool canisSkinSurface; // the primitive is skin and the entity's Material asks for it
uniform vec4 canisSkin;        // depth, pores, oil, water
uniform vec3 canisGroundLight; // what sunlit ground throws back up, see Scene::SetEnvironmentGroundLight
vec3 CanisGroundLight(vec3 n){return canisGroundLight*(.5-.5*n.y);}
vec3 CanisSkinContribution(vec3 n,vec3 film,vec3 view,vec3 dir,vec3 base){
    vec3 x=mix(vec3(dot(film,dir)),vec3(dot(n,dir)),vec3(.25,.6,.85));
    return base*.8*CanisTissueOnset(x,CanisTissueReach(base,canisSkin.x))+
        vec3(CanisTissueShine(n,film,dir,view,.55,.012*canisSkin.y*canisSkin.y,canisSkin.yzw));
}
// Sky and ground mirrored softly in skin. Without it the shaded side shows nothing but pigment and turns orange.
vec3 CanisSkinSheen(vec3 n,vec3 view){
    return vec3(.045+(.10+.14*canisSkin.z+.2*canisSkin.w)*pow(1.-clamp(dot(n,view),0.,1.),4.));
}
uniform bool canisPersonPart;  // cloth, hair or eyes: the green of roughnessMap is the model's own roughness
vec3 CanisPartContribution(vec3 n,vec3 view,vec3 dir,vec3 base,float rough){
    vec3 h=normalize(dir+view);
    float nl=max(dot(n,dir),0.);
    return base*.8*nl+vec3(CanisTissueLobe(nl,max(dot(n,view),.001),max(dot(n,h),0.),dot(h,view),max(rough,.2),.04));
}
)glsl";
}
