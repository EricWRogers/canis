    // At most one frame is in flight on the render thread. Scene traversal,
    // SDL events and all window queries stay on the game thread.
    struct PlayerPacket
    {
        struct Layer
        {
            std::vector<Sprite> vertices;
            std::vector<uint32_t> counts;
            std::vector<std::shared_ptr<MaterialImage>> images;
            bool depth;
        };
        ViewportFrame world;
        std::vector<Layer> layers;
        uint32_t width = 0, height = 0;
        int outputWidth = 0, outputHeight = 0;
        bool minimized = false;
    };
    std::unique_ptr<PlayerPacket> collecting;
    std::unique_ptr<PlayerPacket> queued;
    std::mutex gate;
    std::condition_variable changed;
    std::thread worker;
    bool stopping = false;
    std::exception_ptr failure;

    void drain()
    {
        if (!worker.joinable())
            return;
        std::unique_lock lock(gate);
        changed.wait(lock, [&] { return !queued; });
        if (failure)
            std::rethrow_exception(failure);
    }

    void runPlayerQueue()
    {
        std::unique_lock lock(gate);
        for (;;)
        {
            changed.wait(lock, [&] { return stopping || queued; });
            if (!queued)
                break;
            auto &packet = *queued;
            lock.unlock();
            try
            {
                gameViewport.beginPlayerFrame();
                auto image = gameViewport.draw(device(), packet.width, packet.height, packet.world);
                if (!image)
                    throw std::runtime_error("WebGPU player frame failed");
                for (const auto &layer : packet.layers)
                    gameViewport.sprites(layer.vertices, layer.counts, layer.images, layer.depth);
                selectDisplaySource(reinterpret_cast<WGPUTextureView>(image));
                if (!present(nullptr, window, gpu.surface, gpu.config, &packet) &&
                    std::getenv("CANIS_BENCH_TIMING"))
                    std::cerr << "Benchmark missed presentation" << std::endl;
                lock.lock();
            }
            catch (...)
            {
                lock.lock();
                failure = std::current_exception();
            }
            queued.reset();
            changed.notify_all();
        }
    }

    void enqueue()
    {
        drain();
        if (!worker.joinable())
        {
            std::clog << "WebGPU player render thread enabled" << std::endl;
            worker = std::thread([this] { runPlayerQueue(); });
        }
        SDL_GetWindowSizeInPixels(window, &collecting->outputWidth, &collecting->outputHeight);
        collecting->minimized = SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED;
        std::lock_guard lock(gate);
        queued = std::move(collecting);
        changed.notify_one();
    }

    void joinPlayerQueue()
    {
        if (!worker.joinable())
            return;
        {
            std::lock_guard lock(gate);
            stopping = true;
            changed.notify_one();
        }
        worker.join();
    }
