#pragma once
// Light in living skin: how it spreads below the surface, warms shadow edges and folds, and shines on oil and water.
// Light in hair: tone, shine and loose ends of the fibres in a lock.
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
    float slick=mix(.62,.33,finish.y);
    slick=sqrt(sqrt(min(1.,slick*slick*slick*slick+variance*.6)));
    float shine=.78*CanisTissueLobe(nl,nv,nh,hv,wide,.028);
    shine+=(.16+.55*finish.y)*CanisTissueLobe(nl,nv,nh,hv,slick,.031);
    if(finish.z>0.)
        shine+=finish.z*CanisTissueLobe(max(dot(film,l),0.),max(dot(film,v),.001),max(dot(film,h),0.),hv,.23,.022);
    return shine;
}
// Wet skin lets more light in and gives less back.
vec3 CanisTissueWet(vec3 base,float water){return pow(base,vec3(1.+.22*water));}
// A lock of hair: fibres of its own tone that lean a little, catch the light one by one and end one by one.
// Along runs from the root to the tip, across is a number that no two locks share.
float CanisHairLane(float x,float wide){
    float i=mod(floor(x),997.),f=smoothstep(0.,1.,fract(x));
    float a=fract(sin(i*12.9898)*43758.547),b=fract(sin((i+1.)*12.9898)*43758.547);
    return (mix(a,b,f)-.5)*smoothstep(.72,.22,wide);
}
// How much of a pixel the fibres cover. Side is 0 to 1 over the lock, pixels is half its width on screen.
// Close by, fibres end one by one. From afar a lock narrows as a whole and keeps a solid core.
float CanisHairCover(float side,float across,float along,float pixels,float wide,bool loose){
    float edge=abs(2.*side-1.),cover=1.,apart=0.,width=1.;
    if(loose){
        apart=smoothstep(3.,7.,pixels)*smoothstep(.40,.15,wide*64.);
        width=1.-mix(.80,.20,apart)*smoothstep(.60,1.02,along);
        cover=mix(width,clamp((width-edge)*pixels+.5,0.,1.),smoothstep(.5,2.,pixels));
        cover=mix(1.,cover,smoothstep(0.,.05,1.-width));
    }
    float phase=6.28318*across+6.*along;
    cover*=1.-.64*smoothstep(.52,2.35,pixels)*smoothstep(.38+.10*sin(phase),1.09,edge/max(width,.05));
    if(apart>0.){
        float lane=across*64.,next=smoothstep(1.-clamp(wide*64.,.02,1.),1.,fract(lane));
        float chance=mix(fract(sin(floor(lane)*12.9898)*43758.547),fract(sin((floor(lane)+1.)*12.9898)*43758.547),next);
        float stop=1.-.50*chance*chance*chance,start=.05*fract(chance*7.31);
        cover*=mix(1.,smoothstep(stop+.06,stop-.06,along)*smoothstep(start-.02,start+.02,along),apart);
    }
    return cover;
}
// Light that went through a fibre and back out keeps its colour.
vec3 CanisHairTint(vec3 base){return 1.55*pow(base,vec3(.66));}
// Two lobes of shine along a fibre: a clear one from its surface and a broad one in its own colour.
vec3 CanisHairShine(vec3 base,vec3 n,vec3 axis,vec3 l,vec3 v,float rough){
    vec3 h=normalize(l+v);
    float tilt=clamp(.56*(.48-rough),-.09,.09);
    float a=dot(normalize(axis+(.085+tilt)*n),h),b=dot(normalize(axis+(-.14+tilt)*n),h);
    float exponent=clamp(21./(rough*rough),38.,230.);
    vec3 tint=CanisHairTint(base);
    return 1.34*(mix(vec3(.016),.085*tint,.5)*pow(max(0.,1.-a*a),exponent)+.086*tint*pow(max(0.,1.-b*b),exponent*.34))*smoothstep(-.16,.7,dot(n,l));
}
// Fibres pass light on to each other, so a lock never ends in a hard terminator. Light from behind shines through its edge.
vec3 CanisHairLight(vec3 base,vec3 n,vec3 axis,vec3 l,vec3 v,float rough,float lock){
    float nl=dot(n,l);
    vec3 lit=.84*base*(.11+.76*mix(max(nl,0.),max(0.,(nl+.45)/1.45),.55*lock));
    float back=smoothstep(.02,.91,-nl)*smoothstep(.08,.91,-dot(l,v)),grazing=1.-smoothstep(.06,.8,abs(dot(n,v)));
    return lit+CanisHairShine(base,n,axis,l,v,rough)+.47*lock*back*sqrt(base)*(.28+.72*grazing);
}
// Hair mirrors the open sky along each fibre, so its dark side never closes up.
vec3 CanisHairSky(vec3 base,vec3 axis,vec3 v,float rough,float lock){
    return base*(1.+.35*lock)+lock*.20*CanisHairTint(base)*(1.15-rough)*(.35+.65*(1.-abs(dot(axis,v))));
}
)glsl";
    // Expanded by Shader::CompileSource at [CANIS SKIN LIGHTING], for material shaders that light people.
    inline constexpr const char *TissueSurfaceGLSL = R"glsl(
uniform bool canisSkinSurface; // the primitive is skin and the entity's Material asks for it
uniform vec4 canisSkin;        // depth, pores, oil, water
uniform vec3 canisGroundLight; // what sunlit ground throws back up, see Scene::SetEnvironmentGroundLight
float canisSkinBare=1.;        // hardly any shine on the hairs of a brow: they belong to the skin's surface but are too dark to be skin
float canisSkinFilm=0.;        // how oily the model itself is here, from CanisSkinOil
// The roughness of a face is drawn with the film of oil on it: thick on the nose, the forehead and the cheekbones.
void CanisSkinOil(float rough,vec3 base){
    canisSkinFilm=smoothstep(.57,.36,rough);
    canisSkinBare=.15+.85*smoothstep(.010,.040,dot(base,vec3(.2126,.7152,.0722)));
}
vec3 CanisGroundLight(vec3 n){return canisGroundLight*(.5-.5*n.y);}
vec3 CanisSkinContribution(vec3 n,vec3 film,vec3 view,vec3 dir,vec3 base){
    vec3 x=mix(vec3(dot(film,dir)),vec3(dot(n,dir)),vec3(.25,.6,.85));
    // The .8 stands for light that is not yet divided by pi, so the shine has to be as strong: .8 pi.
    return base*.8*CanisTissueOnset(x,CanisTissueReach(base,canisSkin.x))+
        2.5*canisSkinBare*vec3(CanisTissueShine(n,film,dir,view,mix(.57,.47,canisSkinFilm),.012*canisSkin.y*canisSkin.y,
            vec3(canisSkin.y,min(1.,canisSkin.z*(.6+2.4*canisSkinFilm)),canisSkin.w)));
}
// Sky and ground mirrored softly in skin. Without it the shaded side shows nothing but pigment and turns orange.
vec3 CanisSkinSheen(vec3 n,vec3 view){
    return canisSkinBare*vec3(.045+(.10+.14*canisSkin.z+.2*canisSkin.w)*pow(1.-clamp(dot(n,view),0.,1.),4.));
}
uniform bool canisPersonPart;  // cloth, hair or eyes: the green of roughnessMap is the model's own roughness
vec3 CanisPartContribution(vec3 n,vec3 view,vec3 dir,vec3 base,float rough){
    vec3 h=normalize(dir+view);
    float nl=max(dot(n,dir),0.);
    return base*.8*nl+vec3(CanisTissueLobe(nl,max(dot(n,view),.001),max(dot(n,h),0.),dot(h,view),max(rough,.2),.04));
}
uniform int canisGroom;        // 1: locks of hair, 2: and the target takes a part of a pixel, by alpha
vec3 canisHairAxis=vec3(0.,1.,0.);
float canisHairLock=0.;        // 1 on a lock, 0 on the scalp
// Groom holds the role of the strand, 1 to 4, and half the way across it. Returns how much of the pixel is hair.
float CanisHairSurface(vec2 uv,float groom,vec3 world,vec3 view,inout vec3 base,inout vec3 n,inout float rough){
    float role=floor(groom+.001),side=clamp(2.*(groom-role),0.,1.),along=1.-uv.y;
    float wide=fwidth(uv.x),pixels=.5/max(fwidth(groom)*2.,.00001);
    vec3 x=dFdx(world),y=dFdy(world);
    vec2 a=dFdx(uv),b=dFdy(uv);
    if(dot(n,view)<0.)n=-n;
    float det=a.y*b.x-a.x*b.y;
    vec3 u=(y*a.y-x*b.y)*sign(det),v=(y*a.x-x*b.x)*sign(det);
    u-=dot(n,u)*n;v-=dot(n,v)*n;
    u=dot(u,u)>1.e-26 ? normalize(u) : vec3(0.);
    canisHairAxis=dot(v,v)>1.e-26 ? normalize(v) : vec3(0.,1.,0.);
    if(role<2.)return 1.;
    canisHairLock=1.;
    if(wide*58.>=.72)return CanisHairCover(side,uv.x,along,pixels,wide,role>3.5); // finer than a pixel, a lock is one tone
    float s=uv.x+.004*sin(7.*along+40.*uv.x)+.0016*sin(19.*along+97.*uv.x);
    float single=CanisHairLane(s*460.+7.,wide*460.),strand=CanisHairLane(s*171.+3.,wide*171.),clump=CanisHairLane(s*58.,wide*58.);
    base*=max(.35,1.+.55*(.62*clump+.60*strand+.52*single));
    base=mix(base,base*vec3(1.13,.99,.84),clamp(2.*CanisHairLane(s*113.+11.,wide*113.),-.6,.6));
    float lean=.75*CanisHairLane(s*83.+5.,wide*83.)+.85*CanisHairLane(s*233.+9.,wide*233.)+.6*single;
    n=normalize(n+.34*lean*u);
    canisHairAxis=normalize(canisHairAxis+.10*(strand+single)*n+.05*clump*u);
    rough=clamp(.90*rough+.14*strand,.2,.94);
    return CanisHairCover(side,uv.x,along,pixels,wide,role>3.5);
}
)glsl";
}
