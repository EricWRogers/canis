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
    let oily=mix(.62,.40,finish.y);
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
fn skinContribution(n:vec3f,view:vec3f,dir:vec3f,base:vec3f)->vec3f {
    let x=mix(vec3f(dot(skinFilm,dir)),vec3f(dot(n,dir)),vec3f(.25,.6,.85));
    return base*.8*tissueOnset(x,tissueReach(base,skin.x))+
        vec3f(tissueShine(n,skinFilm,dir,view,.55,.012*skin.y*skin.y,skin.yzw));
}
fn skinSheen(n:vec3f,view:vec3f)->vec3f {
    return vec3f(.045+(.10+.14*skin.z+.2*skin.w)*pow(1.-saturate(dot(n,view)),4.));
}
// Set for the cloth, hair and eyes of a person: the model's own roughness.
var<private> partRough:f32;
fn partContribution(n:vec3f,view:vec3f,dir:vec3f,base:vec3f)->vec3f {
    let h=normalize(dir+view); let nl=max(dot(n,dir),0.);
    return base*.8*nl+vec3f(tissueLobe(nl,max(dot(n,view),.001),max(dot(n,h),0.),dot(h,view),max(partRough,.2),.04));
}
)WGSL"
