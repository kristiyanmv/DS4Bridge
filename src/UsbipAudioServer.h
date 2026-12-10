#pragma once

#include "Uac1Device.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class VirtualAudioEndpoint {
public:
    VirtualAudioEndpoint(uint8_t devNum, const std::string& busId, const std::string& product, const std::string& serial);
    ~VirtualAudioEndpoint();

    const std::string& BusId() const { return busId_; }
    uint8_t DeviceNumber() const { return devNum_; }

    bool IsPlaybackActive();
    size_t AvailableSamplePairs();
    size_t ReadPlaybackStereo(int16_t* leftOut, int16_t* rightOut, size_t samplePairs, bool& outPlaybackActive);
    void DiscardOldestSamplePairs(size_t samplePairs);
    uint8_t GetDs4DacVolume();
    uint32_t GetSampleRate();

    // Internal hooks used by UsbipAudioServer
    void FillUsbDeviceRecord(std::vector<uint8_t>& dst);
    void HandleControlSetup(
        const Uac1ControlSetup& setup,
        const uint8_t* outData,
        size_t outLen,
        std::vector<uint8_t>& inData,
        int32_t& outStatus);
    size_t WritePlaybackIso(const uint8_t* data, size_t len);

    void SetActiveSocket(uintptr_t sock);
    void CloseActiveSocket();

private:
    uint8_t devNum_;
    std::string busId_;
    std::mutex mu_;
    Uac1Device uac_{};
    std::mutex sockMu_;
    uintptr_t activeSock_ = ~uintptr_t(0);
};

class UsbipAudioServer {
public:
    UsbipAudioServer();
    ~UsbipAudioServer();

    bool Start();
    void Stop();

    uint16_t Port() const { return port_.load(); }
    bool IsRunning() const { return running_.load(); }

    std::shared_ptr<VirtualAudioEndpoint> AddEndpoint(
        const std::string& productLabel,
        const std::string& serialLabel);
    void RemoveEndpoint(const std::shared_ptr<VirtualAudioEndpoint>& ep);

    std::vector<std::shared_ptr<VirtualAudioEndpoint>> SnapshotEndpoints();
    std::shared_ptr<VirtualAudioEndpoint> FindEndpointByBusId(const std::string& busId);

private:
    void AcceptLoop();
    void HandleClient(uintptr_t clientSock);

    std::atomic<bool> running_{ false };
    std::atomic<bool> stopRequested_{ false };
    std::atomic<uint16_t> port_{ 0 };
    std::atomic<uint32_t> nextDevNum_{ 1 };
    uintptr_t listenSock_ = ~uintptr_t(0);
    std::thread acceptThread_;
    bool wsaInitialized_ = false;

    std::mutex epMu_;
    std::vector<std::shared_ptr<VirtualAudioEndpoint>> endpoints_;
};
