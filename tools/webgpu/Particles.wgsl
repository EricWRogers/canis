// Canis VfxGraph uses negative softness for solid faces and sprite atlas rows.
@group(0) @binding(0) var<uniform> projection: mat4x4f;
@group(0) @binding(1) var sprites: texture_2d<f32>;
@group(0) @binding(2) var filtering: sampler;

struct Particle {
    @builtin(position) position: vec4f,
    @location(0) coord: vec2f,
    @location(1) tint: vec4f,
    @location(2) softness: f32,
}

@vertex fn particleVertex(@location(0) position: vec3f, @location(1) coord: vec2f,
                          @location(2) tint: vec4f, @location(3) softness: f32) -> Particle {
    var clip = projection * vec4f(position, 1);
    clip.z = (clip.z + clip.w) * 0.5;
    return Particle(clip, coord, tint, softness);
}

@fragment fn particleFragment(p: Particle) -> @location(0) vec4f {
    if p.softness < -1.5 {
        let row = floor(-p.softness - 1.5);
        let uv = (vec2f(.5) + p.coord * vec2f(.5, -.5)) * 63. + vec2f(.5, .5 + row * 64.);
        return p.tint * textureSampleLevel(sprites, filtering, uv / vec2f(textureDimensions(sprites)), 0.);
    }
    let d = dot(p.coord, p.coord);
    let fade = 1. - smoothstep(1. - max(.001, p.softness), 1., d);
    return vec4f(p.tint.rgb, p.tint.a * select(fade, 1., p.softness < 0.));
}
