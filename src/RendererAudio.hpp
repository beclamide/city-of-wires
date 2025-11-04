#pragma once

#include <soloud.h>
#include <soloud_wav.h>
#include <memory>
#include <string>

namespace pcengine {

class RendererAudio {
public:
    RendererAudio();
    ~RendererAudio();

    RendererAudio(const RendererAudio&) = delete;
    RendererAudio& operator=(const RendererAudio&) = delete;

    bool initialize();
    void shutdown();
    
    bool loadAmbientSound(const std::string& path);
    void playAmbient();
    void stopAmbient();
    void setAmbientVolume(float volume); // 0.0 to 1.0
    
    bool isInitialized() const { return initialized_; }

private:
    bool initialized_ = false;
    SoLoud::Soloud soloud_; // SoLoud engine core
    SoLoud::Wav ambientSound_; // Ambient rain sound
    unsigned int ambientHandle_ = 0; // Handle to playing sound
};

} // namespace pcengine

