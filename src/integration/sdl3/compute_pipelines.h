#pragma once
#include <SDL3/SDL.h>
#include <mutex>

namespace mlt {

// One device, immutable embedded shader binaries. Attach before replay and
// release after all borrowers and the warm-up thread finish. Standalone
// canvases can omit the cache and own their pipelines directly.
class ComputePipelines {
    std::mutex mutex;
public:
    enum Program { canvas8, canvas16, finish, stroke_page, program_count };
private:
    SDL_GPUComputePipeline* programs[program_count]{};
public:
    SDL_GPUDevice* device=nullptr;
#if defined(TESTING)
    unsigned creations=0;
#endif

    SDL_GPUComputePipeline* acquire(Program slot,const SDL_GPUComputePipelineCreateInfo& info) {
        std::lock_guard<std::mutex> lock(mutex);
        auto& program=programs[slot];
        if (!program) {
            program=SDL_CreateGPUComputePipeline(device,&info);
#if defined(TESTING)
            if (program) ++creations;
#endif
        }
        return program;
    }

    void release() {
        for (auto& program:programs) {
            if (program) SDL_ReleaseGPUComputePipeline(device,program);
            program=nullptr;
        }
        device=nullptr;
#if defined(TESTING)
        creations=0;
#endif
    }
};

} // namespace mlt
