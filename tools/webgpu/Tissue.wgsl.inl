R"WGSL(
// The twin of include/Canis/TissueLighting.hpp. Keep both alike.
fn tissueReach(base:vec3f,depth:f32)->vec3f {
    let pale=smoothstep(.015,.42,dot(base,vec3f(.2126,.7152,.0722)));
    return depth*vec3f(.34,.135,.075)*mix(.55,1.,pale);
}
fn tissueOnset(x:vec3f,reach:vec3f)->vec3f {
    return (x+sqrt(x*x+reach*reach))/(1.+sqrt(1.+reach*reach));
}
fn tissueShadow(seen:f32,reach:vec3f)->vec3f {
    return seen+min(2.4*reach,vec3f(.95))*seen*(1.-seen);
}
fn tissueLobe(nl:f32,nv:f32,nh:f32,hv:f32,rough:f32,f0:f32)->f32 {
    let a=rough*rough; let k=.5*a+.0001; let d=nh*nh*(a*a-1.)+1.;
    let shape=min(.25*a*a/max(3.141593*d*d*(nv*(1.-k)+k)*(nl*(1.-k)+k),1.e-6),24.);
    return (f0+(1.-f0)*pow(1.-saturate(hv),5.))*shape*nl;
}
fn tissueShine(n:vec3f,film:vec3f,l:vec3f,v:vec3f,rough:f32,variance:f32,finish:vec3f)->f32 {
    let h=normalize(l+v);
    let hv=dot(h,v); let nv=max(dot(n,v),.001); let nl=max(dot(n,l),0.); let nh=max(dot(n,h),0.);
    let wide=sqrt(sqrt(min(1.,rough*rough*rough*rough+variance)));
    let oily=mix(.62,.33,finish.y);
    let slick=sqrt(sqrt(min(1.,oily*oily*oily*oily+variance*.6)));
    var shine=.78*tissueLobe(nl,nv,nh,hv,wide,.028);
    shine+=(.16+.55*finish.y)*tissueLobe(nl,nv,nh,hv,slick,.031);
    if(finish.z>0.) {
        shine+=finish.z*tissueLobe(max(dot(film,l),0.),max(dot(film,v),.001),max(dot(film,h),0.),hv,.23,.022);
    }
    return shine;
}
// Set by canisLit for a surface of living skin: depth, pores, oil and water. The film is its smooth surface.
var<private> skin:vec4f;
var<private> skinFilm:vec3f;
var<private> skinBare:f32; // hardly any shine on the hairs of a brow: they belong to the skin's surface but are too dark to be skin
fn bareOf(base:vec3f)->f32 { return .15+.85*smoothstep(.010,.040,dot(base,vec3f(.2126,.7152,.0722))); }
var<private> skinOil:f32; // how oily the model itself is here
// The roughness of a face is drawn with the film of oil on it: thick on the nose, the forehead and the cheekbones.
fn oilOf(rough:f32)->f32 { return 1.-smoothstep(.36,.57,rough); }
fn skinContribution(n:vec3f,view:vec3f,dir:vec3f,base:vec3f)->vec3f {
    let x=mix(vec3f(dot(skinFilm,dir)),vec3f(dot(n,dir)),vec3f(.25,.6,.85));
    // The .8 stands for light that is not yet divided by pi, so the shine has to be as strong: .8 pi.
    return base*.8*tissueOnset(x,tissueReach(base,skin.x))+
        2.5*skinBare*vec3f(tissueShine(n,skinFilm,dir,view,mix(.57,.47,skinOil),.012*skin.y*skin.y,
            vec3f(skin.y,min(1.,skin.z*(.6+2.4*skinOil)),skin.w)));
}
fn skinSheen(n:vec3f,view:vec3f)->vec3f {
    return skinBare*vec3f(.045+(.10+.14*skin.z+.2*skin.w)*pow(1.-saturate(dot(n,view)),4.));
}
// Set for the cloth, hair and eyes of a person: the model's own roughness.
var<private> partRough:f32;
fn partContribution(n:vec3f,view:vec3f,dir:vec3f,base:vec3f)->vec3f {
    let h=normalize(dir+view); let nl=max(dot(n,dir),0.);
    return base*.8*nl+vec3f(tissueLobe(nl,max(dot(n,view),.001),max(dot(n,h),0.),dot(h,view),max(partRough,.2),.04));
}
fn hairLane(x:f32,wide:f32)->f32 {
    let whole=floor(x); let i=whole-997.*floor(whole/997.); let f=smoothstep(0.,1.,fract(x));
    let a=fract(sin(i*12.9898)*43758.547); let b=fract(sin((i+1.)*12.9898)*43758.547);
    return (mix(a,b,f)-.5)*(1.-smoothstep(.22,.72,wide));
}
fn hairCover(side:f32,across:f32,along:f32,pixels:f32,wide:f32,loose:bool)->f32 {
    let edge=abs(2.*side-1.); var cover=1.; var apart=0.; var width=1.;
    if(loose) {
        apart=smoothstep(3.,7.,pixels)*(1.-smoothstep(.15,.40,wide*64.));
        width=1.-mix(.80,.20,apart)*smoothstep(.60,1.02,along);
        cover=mix(width,saturate((width-edge)*pixels+.5),smoothstep(.5,2.,pixels));
        cover=mix(1.,cover,smoothstep(0.,.05,1.-width));
    }
    let phase=6.28318*across+6.*along;
    cover*=1.-.64*smoothstep(.52,2.35,pixels)*smoothstep(.38+.10*sin(phase),1.09,edge/max(width,.05));
    if(apart>0.) {
        let lane=across*64.; let next=smoothstep(1.-clamp(wide*64.,.02,1.),1.,fract(lane));
        let chance=mix(fract(sin(floor(lane)*12.9898)*43758.547),fract(sin((floor(lane)+1.)*12.9898)*43758.547),next);
        let stop=1.-.50*chance*chance*chance; let start=.05*fract(chance*7.31);
        cover*=mix(1.,(1.-smoothstep(stop-.06,stop+.06,along))*smoothstep(start-.02,start+.02,along),apart);
    }
    return cover;
}
// Set for a person's hair: the way along the fibres, 1 on a lock or 0 on the scalp, and how much of the pixel is hair.
var<private> hairAxis:vec3f;
var<private> hairLock:f32;
var<private> hairPart:f32;
var<private> isHair:bool;
// Light that went through a fibre and back out keeps its colour.
fn hairTint(base:vec3f)->vec3f { return 1.55*pow(base,vec3f(.66)); }
fn hairShine(base:vec3f,n:vec3f,l:vec3f,v:vec3f,rough:f32)->vec3f {
    let h=normalize(l+v);
    let tilt=clamp(.56*(.48-rough),-.09,.09);
    let a=dot(normalize(hairAxis+(.085+tilt)*n),h); let b=dot(normalize(hairAxis+(-.14+tilt)*n),h);
    let exponent=clamp(21./(rough*rough),38.,230.);
    let tint=hairTint(base);
    return 1.34*(mix(vec3f(.016),.085*tint,.5)*pow(max(0.,1.-a*a),exponent)+.086*tint*pow(max(0.,1.-b*b),exponent*.34))*smoothstep(-.16,.7,dot(n,l));
}
fn hairLight(base:vec3f,n:vec3f,l:vec3f,v:vec3f,rough:f32)->vec3f {
    let nl=dot(n,l);
    let lit=.84*base*(.11+.76*mix(max(nl,0.),max(0.,(nl+.45)/1.45),.55*hairLock));
    let back=smoothstep(.02,.91,-nl)*smoothstep(.08,.91,-dot(l,v)); let grazing=1.-smoothstep(.06,.8,abs(dot(n,v)));
    return lit+hairShine(base,n,l,v,rough)+.47*hairLock*back*sqrt(base)*(.28+.72*grazing);
}
fn hairSky(base:vec3f,v:vec3f,rough:f32)->vec3f {
    return base*(1.+.35*hairLock)+hairLock*.20*hairTint(base)*(1.15-rough)*(.35+.65*(1.-abs(dot(hairAxis,v))));
}
// The derivatives come from outside, where every pixel takes them.
fn hairSurface(uv:vec2f,groom:f32,view:vec3f,x:vec3f,y:vec3f,a:vec2f,b:vec2f,across:f32,base:ptr<function,vec3f>,normal:ptr<function,vec3f>) {
    isHair=true; hairLock=0.; hairPart=1.;
    let role=floor(groom+.001); let side=saturate(2.*(groom-role)); let along=1.-uv.y;
    let wide=abs(a.x)+abs(b.x); let pixels=.5/max(across*2.,.00001);
    var n=*normal;
    if(dot(n,view)<0.) { n=-n; }
    // Screen rows run down here and up in OpenGL, which turns y and b around. Both enter each product once.
    let det=a.x*b.y-a.y*b.x;
    var u=(x*b.y-y*a.y)*sign(det); var v=(x*b.x-y*a.x)*sign(det);
    u-=dot(n,u)*n; v-=dot(n,v)*n;
    u=select(vec3f(0),normalize(u),dot(u,u)>1.e-26);
    hairAxis=select(vec3f(0,1,0),normalize(v),dot(v,v)>1.e-26);
    if(role>=2.) { hairLock=1.; }
    if(role>=2. && wide*58.<.72) { // finer than a pixel, a lock is one tone
        let s=uv.x+.004*sin(7.*along+40.*uv.x)+.0016*sin(19.*along+97.*uv.x);
        let single=hairLane(s*460.+7.,wide*460.); let strand=hairLane(s*171.+3.,wide*171.); let clump=hairLane(s*58.,wide*58.);
        var c=*base*max(.35,1.+.55*(.62*clump+.60*strand+.52*single));
        c=mix(c,c*vec3f(1.13,.99,.84),clamp(2.*hairLane(s*113.+11.,wide*113.),-.6,.6));
        *base=c;
        let lean=.75*hairLane(s*83.+5.,wide*83.)+.85*hairLane(s*233.+9.,wide*233.)+.6*single;
        n=normalize(n+.34*lean*u);
        hairAxis=normalize(hairAxis+.10*(strand+single)*n+.05*clump*u);
        partRough=clamp(.90*partRough+.14*strand,.2,.94);
    }
    if(role>=2.) { hairPart=hairCover(side,uv.x,along,pixels,wide,role>3.5); }
    *normal=n;
}
)WGSL"
