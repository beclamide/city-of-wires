#include "RendererAudio.hpp"
#include <cstdio>
#include <iostream>

namespace pcengine {

RendererAudio::RendererAudio() = default;

RendererAudio::~RendererAudio() {
    shutdown();
}

bool RendererAudio::initialize() {
    if (initialized_) {
        return true;
    }
    
    // Initialize SoLoud engine
    auto result = soloud_.init();
    if (result != SoLoud::SO_NO_ERROR) {
        std::cerr << "Failed to initialize SoLoud audio engine: " << result << std::endl;
        return false;
    }
    
    initialized_ = true;
    std::cout << "Audio engine initialized successfully" << std::endl;
    return true;
}

void RendererAudio::shutdown() {
    if (!initialized_) {
        return;
    }
    
    // Stop any playing sounds
    stopAmbient();
    
    // Deinitialize SoLoud engine
    soloud_.deinit();
    
    initialized_ = false;
    std::cout << "Audio engine shut down" << std::endl;
}

bool RendererAudio::loadAmbientSound(const std::string& path) {
    if (!initialized_) {
        std::cerr << "Cannot load sound: audio engine not initialized" << std::endl;
        return false;
    }
    
    auto result = ambientSound_.load(path.c_str());
    if (result != SoLoud::SO_NO_ERROR) {
        std::cerr << "Failed to load ambient sound from '" << path << "': " << result << std::endl;
        return false;
    }
    
    std::cout << "Loaded ambient sound: " << path << std::endl;
    return true;
}

void RendererAudio::playAmbient() {
    if (!initialized_) {
        return;
    }
    
    if (ambientHandle_ != 0) {
        // Already playing
        return;
    }
    
    // Set looping
    ambientSound_.setLooping(true);
    
    // Play the sound and store handle
    ambientHandle_ = soloud_.play(ambientSound_);
    
    std::cout << "Started playing ambient sound" << std::endl;
}

void RendererAudio::stopAmbient() {
    if (!initialized_ || ambientHandle_ == 0) {
        return;
    }
    
    soloud_.stop(ambientHandle_);
    ambientHandle_ = 0;
    
    std::cout << "Stopped ambient sound" << std::endl;
}

void RendererAudio::setAmbientVolume(float volume) {
    if (!initialized_) {
        return;
    }
    
    // Clamp volume to [0.0, 1.0]
    if (volume < 0.0f) volume = 0.0f;
    if (volume > 1.0f) volume = 1.0f;
    
    ambientSound_.setVolume(volume);
    
    // Update currently playing sound if active
    if (ambientHandle_ != 0) {
        soloud_.setVolume(ambientHandle_, volume);
    }
}

} // namespace pcengine

