        for name in [
            c"VK_KHR_external_memory_capabilities",
            c"VK_KHR_external_fence_capabilities",
            c"VK_KHR_external_semaphore_capabilities",
        ] {
            if !extensions.contains(&name) {
                extensions.push(name);
            }
        }
