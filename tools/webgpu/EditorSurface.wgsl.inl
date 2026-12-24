R"WGSL(
fn sgHash12(p:vec2f)->f32 {
    var q = fract(p.xyx*.1031);
    q += vec3f(dot(q,q.yzx+33.33));
    return fract((q.x+q.y)*q.z);
}
fn sgValueNoise(uv:vec2f)->f32 {
    let p=floor(uv); let f=fract(uv); let t=f*f*(3.-2.*f);
    return mix(mix(sgHash12(p),sgHash12(p+vec2f(1,0)),t.x),
               mix(sgHash12(p+vec2f(0,1)),sgHash12(p+1.),t.x),t.y);
}
fn sgVoronoiNoise(uv:vec2f)->f32 {
    var first=8.; var second=8.;
    for(var y=-1;y<=1;y++) {
        for(var x=-1;x<=1;x++) {
            let offset=vec2f(f32(x),f32(y)); let p=floor(uv)+offset;
            let d=offset+vec2f(sgHash12(p+vec2f(17.17,91.73)),sgHash12(p+vec2f(53.31,11.27)))-fract(uv);
            let dd=dot(d,d); second=min(second,max(first,dd)); first=min(first,dd);
        }
    }
    return saturate(1.-(sqrt(second)-sqrt(first))*3.5);
}
fn sgLightTerm(n:vec3f,l:vec3f,eye:vec3f,amount:f32,soft:f32,spec:bool)->f32 {
    let diffuse=saturate(dot(n,l));
    if(spec) {
        let h=eye+l;
        return diffuse*pow(max(dot(n,h*inverseSqrt(max(dot(h,h),.000001))),0.),clamp(amount,1.,256.));
    }
    let steps=max(floor(amount),2.)-1.;
    return mix(floor(diffuse*steps+.5)/steps,diffuse,saturate(soft));
}
fn sgLight(p:vec3f,normal:vec3f,amount:f32,soft:f32,spec:bool)->vec3f {
    let n=normalize(normal); let l= -camera.light.xyz; let eye=normalize(camera.eyeSpacing.xyz-p);
    var c=select(camera.ambient.xyz,vec3f(0),spec);
    c+=camera.sun.xyz*sgLightTerm(n,l,eye,amount,0.,spec)*sunlight(p,dot(n,l));
    for(var i=0u;i<camera.lightCount;i++) {
        let light=camera.lights[i]; let d=light.positionRange.xyz-p; let dist=length(d);
        let dir=d/max(.0001,dist); let range=light.positionRange.w;
        var w=select(1.,saturate(1.-dist/max(.0001,range)),range>.0001);
        w*=w;
        let outer=light.directionOuter.w;
        if(outer>=0.) {w*=smoothstep(outer,max(outer+.0001,light.cone.x),dot(light.directionOuter.xyz,-dir));}
        c+=light.colorIntensity.rgb*light.colorIntensity.a*w*sgLightTerm(n,dir,eye,amount,soft,spec);
    }
    return c;
}
fn sgToonLighting(p:vec3f,n:vec3f,bands:f32,soft:f32)->vec3f {return sgLight(p,n,bands,soft,false);}
fn sgSpecularLighting(p:vec3f,n:vec3f,power:f32)->vec3f {return sgLight(p,n,power,0.,true);}

fn CanisProbeLighting(p:vec3f,n:vec3f,eye:vec3f,base:vec3f,rough:f32,f0:vec3f,diffuse:f32)->vec3f {
    let b=array<f32,9>(.282095,.488603*n.y,.488603*n.z,.488603*n.x,1.092548*n.x*n.y,
        1.092548*n.y*n.z,.315392*(3.*n.z*n.z-1.),1.092548*n.x*n.z,.546274*(n.x*n.x-n.y*n.y));
    let r=reflect(-eye,n);
    let fresnel=f0+(1.-f0)*pow(1.-saturate(dot(n,eye)),5.);
    var total=0.; var c=vec3f(0);
    for(var i=0;i<i32(camera.probeInfo.x);i++) {
        let probe=camera.probes[i]; let local=p-probe.position.xyz; let extent=probe.extent.xyz;
        let edge=extent+probe.params.x-abs(local);
        let weight=saturate(min(edge.x,min(edge.y,edge.z))/max(probe.params.x,.001));
        if(weight<=0.) {continue;}
        let positive=r>=vec3f(0);
        let safe=select(vec3f(-1),vec3f(1),positive)*max(abs(r),vec3f(.00001));
        let d=(select(-extent,extent,positive)-local)/safe;
        let exitDist=min(d.x,min(d.y,d.z));
        if(exitDist<=.0001) {continue;}
        let dir=local+r*exitDist; let lod=saturate(rough)*6.;
        let a=textureSampleLevel(probeMaps,probeSampler,dir,i32(camera.probeInfo.y)+i,lod).rgb;
        let z=textureSampleLevel(probeMaps,probeSampler,dir,i32(camera.probeInfo.z)+i,lod).rgb;
        var sh=vec3f(0);
        // Constant indices keep the SH basis out of decorated SPIR-V function arrays.
        sh+=camera.probes[i].sh[0].xyz*b[0];
        sh+=camera.probes[i].sh[1].xyz*b[1];
        sh+=camera.probes[i].sh[2].xyz*b[2];
        sh+=camera.probes[i].sh[3].xyz*b[3];
        sh+=camera.probes[i].sh[4].xyz*b[4];
        sh+=camera.probes[i].sh[5].xyz*b[5];
        sh+=camera.probes[i].sh[6].xyz*b[6];
        sh+=camera.probes[i].sh[7].xyz*b[7];
        sh+=camera.probes[i].sh[8].xyz*b[8];
        c+=weight*(max(sh,vec3f(0))*base*(1.-fresnel)*diffuse*probe.params.y+
            mix(a,z,camera.probeInfo.w)*fresnel*probe.params.z);
        total+=weight;
    }
    return c/max(total,1.);
}
@group(1) @binding(12) var opaqueColor:texture_2d<f32>;
@group(1) @binding(13) var opaqueDepth:texture_depth_2d;
fn sgSceneColor(uv:vec2f)->vec4f {
    let size=vec2f(textureDimensions(opaqueColor));
    let st=clamp(vec2f(uv.x,1.-uv.y),.5/size,1.-.5/size);
    return vec4f(textureSampleLevel(opaqueColor,baseSampler,st,0.).rgb,1.);
}
fn sgEyeDepth(clip:vec4f,depth:f32)->f32 {
    let ndc=(clip.xy/camera.viewport.xy*2.-1.)*vec2f(1,-1);
    let eye=camera.inverseProjection*vec4f(ndc,depth*2.-1.,1.);
    return -eye.z/eye.w;
}
fn sgSceneDepthDifference(clip:vec4f)->f32 {
    let z=textureLoad(opaqueDepth,vec2i(clip.xy),0);
    return max(0.,sgEyeDepth(clip,z)-sgEyeDepth(clip,clip.z));
}
fn surface(v:Vertex)->vec4f {
    let fragmentUV=v.uv; let fragmentNormal=v.normal; let fragmentWorldPos=v.world;
    let fragmentLocalPos=v.object.xyz; let cameraPosition=camera.eyeSpacing.xyz;
    let ambientLightLinear=camera.ambient.xyz; let TIME=camera.viewport.z;
    // CANIS_SURFACE_CASES
    return canisLit(v,v.uv,false);
}
)WGSL"
