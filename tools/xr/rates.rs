// wgpu-core translates passes synchronously at command encoder finish.
// Scope alternate rates to the exact peripheral rectangles of one eye.
std::thread_local! {
    pub static CANIS_RATES: core::cell::Cell<[[u32; 6]; 8]> = const { core::cell::Cell::new([[0;6];8]) };
    pub static CANIS_RATE_DRAWS: core::cell::Cell<u32> = const { core::cell::Cell::new(0) };
}
impl CommandEncoder {
    unsafe fn canis_rate(&self, rect: Option<&crate::Rect<u32>>) {
        if !self.device.enabled_extensions.contains(&c"VK_KHR_fragment_shading_rate") { return; }
        let mut size = vk::Extent2D { width: 1, height: 1 };
        if let Some(r) = rect {
            for [x,y,w,h,sx,sy] in CANIS_RATES.get() {
                if w > 0 && h > 0 && (x,y,w,h) == (r.x,r.y,r.w,r.h) {
                    size = vk::Extent2D { width: sx, height: sy };
                    CANIS_RATE_DRAWS.set(CANIS_RATE_DRAWS.get()+1);
                    break;
                }
            }
        }
        let ext = ash::khr::fragment_shading_rate::Device::new(&self.device.instance.raw, &self.device.raw);
        unsafe { (ext.fp().cmd_set_fragment_shading_rate_khr)(self.active, &size,
            &[vk::FragmentShadingRateCombinerOpKHR::KEEP; 2]) };
    }
}
