#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mmsystem.h>

#include "UsbipAudioServer.h"

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <deque>

namespace {

constexpr uint16_t kUsbipProtocolVersion = 0x0111;
constexpr uint16_t kOpReqImport = 0x8003;
constexpr uint16_t kOpRepImport = 0x0003;
constexpr uint16_t kOpReqDevlist = 0x8005;
constexpr uint16_t kOpRepDevlist = 0x0005;

constexpr uint32_t kCmdSubmit = 0x00000001u;
constexpr uint32_t kCmdUnlink = 0x00000002u;
constexpr uint32_t kRetSubmit = 0x00000003u;
constexpr uint32_t kRetUnlink = 0x00000004u;

constexpr uint32_t kDirOut = 0u;
constexpr uint32_t kDirIn = 1u;
constexpr uint32_t kUsbSpeedFull = 2u;
constexpr uint32_t kNoIsoPackets = 0xFFFFFFFFu;

constexpr int32_t kStatusOk = 0;
constexpr int32_t kStatusInvalid = -22;
constexpr int32_t kStatusPipe = -32;
constexpr int32_t kStatusConnReset = -104;

inline void WriteU16BE(uint8_t* dst, uint16_t v) {
    dst[0] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[1] = static_cast<uint8_t>(v & 0xFFu);
}

inline void WriteU32BE(uint8_t* dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[3] = static_cast<uint8_t>(v & 0xFFu);
}

inline uint16_t ReadU16BE(const uint8_t* src) {
    return static_cast<uint16_t>((static_cast<uint16_t>(src[0]) << 8) | src[1]);
}

inline uint32_t ReadU32BE(const uint8_t* src) {
    return (static_cast<uint32_t>(src[0]) << 24) |
           (static_cast<uint32_t>(src[1]) << 16) |
           (static_cast<uint32_t>(src[2]) << 8) |
           static_cast<uint32_t>(src[3]);
}

bool RecvExact(SOCKET s, void* buf, size_t len) {
    uint8_t* p = static_cast<uint8_t*>(buf);
    size_t got = 0;
    while (got < len) {
        int chunk = static_cast<int>(len - got);
        int r = recv(s, reinterpret_cast<char*>(p + got), chunk, 0);
        if (r <= 0) {
            return false;
        }
        got += static_cast<size_t>(r);
    }
    return true;
}

bool SendAll(SOCKET s, const void* buf, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(buf);
    size_t sent = 0;
    while (sent < len) {
        int chunk = static_cast<int>(len - sent);
        int r = send(s, reinterpret_cast<const char*>(p + sent), chunk, 0);
        if (r <= 0) {
            return false;
        }
        sent += static_cast<size_t>(r);
    }
    return true;
}

std::vector<uint8_t> BuildRetSubmitFrame(
    uint32_t seqnum,
    int32_t status,
    uint32_t actualLength,
    uint32_t startFrame,
    uint32_t numberOfPackets,
    uint32_t errorCount,
    const uint8_t* data,
    size_t dataLen,
    const uint8_t* isoDescBytes,
    size_t isoDescLen)
{
    std::vector<uint8_t> frame(48 + dataLen + isoDescLen, 0);
    WriteU32BE(frame.data() + 0, kRetSubmit);
    WriteU32BE(frame.data() + 4, seqnum);
    // devid (8), direction (12), ep (16) must be 0 in server replies.
    WriteU32BE(frame.data() + 20, static_cast<uint32_t>(status));
    WriteU32BE(frame.data() + 24, actualLength);
    WriteU32BE(frame.data() + 28, startFrame);
    WriteU32BE(frame.data() + 32, numberOfPackets);
    WriteU32BE(frame.data() + 36, errorCount);
    // bytes 40..47 remain zero padding
    if (dataLen > 0 && data) {
        memcpy(frame.data() + 48, data, dataLen);
    }
    if (isoDescLen > 0 && isoDescBytes) {
        memcpy(frame.data() + 48 + dataLen, isoDescBytes, isoDescLen);
    }
    return frame;
}

std::vector<uint8_t> BuildRetUnlinkFrame(uint32_t seqnum, int32_t status) {
    std::vector<uint8_t> frame(48, 0);
    WriteU32BE(frame.data() + 0, kRetUnlink);
    WriteU32BE(frame.data() + 4, seqnum);
    WriteU32BE(frame.data() + 20, static_cast<uint32_t>(status));
    return frame;
}

} // namespace

VirtualAudioEndpoint::VirtualAudioEndpoint(
    uint8_t devNum,
    const std::string& busId,
    const std::string& product,
    const std::string& serial)
    : devNum_(devNum), busId_(busId) {
    Uac1DeviceInit(&uac_, devNum, product.c_str(), serial.c_str());
}

VirtualAudioEndpoint::~VirtualAudioEndpoint() {
    CloseActiveSocket();
}

bool VirtualAudioEndpoint::IsPlaybackActive() {
    std::lock_guard<std::mutex> lock(mu_);
    return Uac1IsPlaybackActive(&uac_) != 0;
}

size_t VirtualAudioEndpoint::AvailableSamplePairs() {
    std::lock_guard<std::mutex> lock(mu_);
    return Uac1AvailableSamplePairs(&uac_);
}

size_t VirtualAudioEndpoint::ReadPlaybackStereo(
    int16_t* leftOut,
    int16_t* rightOut,
    size_t samplePairs,
    bool& outPlaybackActive)
{
    std::lock_guard<std::mutex> lock(mu_);
    outPlaybackActive = (Uac1IsPlaybackActive(&uac_) != 0);
    if (!outPlaybackActive) {
        memset(leftOut, 0, samplePairs * sizeof(int16_t));
        memset(rightOut, 0, samplePairs * sizeof(int16_t));
        return 0;
    }
    return Uac1ReadPlaybackStereo(&uac_, leftOut, rightOut, samplePairs);
}

void VirtualAudioEndpoint::DiscardOldestSamplePairs(size_t samplePairs) {
    std::lock_guard<std::mutex> lock(mu_);
    Uac1DiscardSamplePairs(&uac_, samplePairs);
}

uint8_t VirtualAudioEndpoint::GetDs4DacVolume() {
    std::lock_guard<std::mutex> lock(mu_);
    return Uac1GetDs4DacVolume(&uac_);
}

uint32_t VirtualAudioEndpoint::GetSampleRate() {
    std::lock_guard<std::mutex> lock(mu_);
    return uac_.sampleRate;
}

void VirtualAudioEndpoint::FillUsbDeviceRecord(std::vector<uint8_t>& dst) {
    std::lock_guard<std::mutex> lock(mu_);
    size_t start = dst.size();
    dst.resize(start + 312, 0);
    uint8_t* p = dst.data() + start;

    std::string sysPath = "/sys/devices/platform/ds4bridge/" + busId_;
    memcpy(p, sysPath.data(), (std::min)(sysPath.size(), size_t(255)));
    memcpy(p + 256, busId_.data(), (std::min)(busId_.size(), size_t(31)));

    // Offsets relative to 256+32 = 288:
    WriteU32BE(p + 288, 1u);                // busnum
    WriteU32BE(p + 292, devNum_);           // devnum
    WriteU32BE(p + 296, kUsbSpeedFull);     // speed
    WriteU16BE(p + 300, uac_.vendorId);
    WriteU16BE(p + 302, uac_.productId);
    WriteU16BE(p + 304, 0x0100u);           // bcdDevice
    p[306] = 0x00u;                         // bDeviceClass
    p[307] = 0x00u;                         // bDeviceSubClass
    p[308] = 0x00u;                         // bDeviceProtocol
    p[309] = 0x01u;                         // bConfigurationValue
    p[310] = 0x01u;                         // bNumConfigurations
    p[311] = 0x02u;                         // bNumInterfaces (AudioControl + AudioStreaming)
}

void VirtualAudioEndpoint::HandleControlSetup(
    const Uac1ControlSetup& setup,
    const uint8_t* outData,
    size_t outLen,
    std::vector<uint8_t>& inData,
    int32_t& outStatus)
{
    std::lock_guard<std::mutex> lock(mu_);
    inData.resize(setup.length > 0 ? setup.length : 1, 0);
    size_t inLen = 0;
    outStatus = Uac1HandleControl(
        &uac_, &setup, outData, outLen, inData.data(), inData.size(), &inLen);
    inData.resize(inLen);
}

size_t VirtualAudioEndpoint::WritePlaybackIso(const uint8_t* data, size_t len) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!Uac1IsPlaybackActive(&uac_)) {
        return len; // Discard pre-activation frames cleanly without wedging host
    }
    return Uac1WritePlaybackPcmBytes(&uac_, data, len);
}

void VirtualAudioEndpoint::SetActiveSocket(uintptr_t sock) {
    std::lock_guard<std::mutex> lock(sockMu_);
    if (activeSock_ != ~uintptr_t(0) && activeSock_ != sock) {
        closesocket(static_cast<SOCKET>(activeSock_));
    }
    activeSock_ = sock;
}

void VirtualAudioEndpoint::CloseActiveSocket() {
    std::lock_guard<std::mutex> lock(sockMu_);
    if (activeSock_ != ~uintptr_t(0)) {
        closesocket(static_cast<SOCKET>(activeSock_));
        activeSock_ = ~uintptr_t(0);
    }
}

UsbipAudioServer::UsbipAudioServer() = default;

UsbipAudioServer::~UsbipAudioServer() {
    Stop();
}

bool UsbipAudioServer::Start() {
    if (running_.load()) {
        return true;
    }

    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        return false;
    }
    wsaInitialized_ = true;

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        WSACleanup();
        wsaInitialized_ = false;
        return false;
    }

    BOOL reuse = TRUE;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(3240);

    if (bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        addr.sin_port = 0; // Fall back to any ephemeral loopback port if 3240 is occupied
        if (bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
            closesocket(s);
            WSACleanup();
            wsaInitialized_ = false;
            return false;
        }
    }

    if (listen(s, SOMAXCONN) != 0) {
        closesocket(s);
        WSACleanup();
        wsaInitialized_ = false;
        return false;
    }

    sockaddr_in bound{};
    int boundLen = sizeof(bound);
    if (getsockname(s, reinterpret_cast<sockaddr*>(&bound), &boundLen) == 0) {
        port_.store(ntohs(bound.sin_port));
    }

    listenSock_ = static_cast<uintptr_t>(s);
    stopRequested_.store(false);
    running_.store(true);
    acceptThread_ = std::thread(&UsbipAudioServer::AcceptLoop, this);
    return true;
}

void UsbipAudioServer::Stop() {
    stopRequested_.store(true);
    if (listenSock_ != ~uintptr_t(0)) {
        closesocket(static_cast<SOCKET>(listenSock_));
        listenSock_ = ~uintptr_t(0);
    }

    {
        std::lock_guard<std::mutex> lock(epMu_);
        for (auto& ep : endpoints_) {
            if (ep) {
                ep->CloseActiveSocket();
            }
        }
        endpoints_.clear();
    }

    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }
    running_.store(false);
    port_.store(0);

    if (wsaInitialized_) {
        WSACleanup();
        wsaInitialized_ = false;
    }
}

std::shared_ptr<VirtualAudioEndpoint> UsbipAudioServer::AddEndpoint(
    const std::string& productLabel,
    const std::string& serialLabel)
{
    uint32_t n = nextDevNum_.fetch_add(1);
    uint8_t devNum = static_cast<uint8_t>(((n - 1u) % 250u) + 1u);
    std::string busId = "1-" + std::to_string(n);
    auto ep = std::make_shared<VirtualAudioEndpoint>(devNum, busId, productLabel, serialLabel);
    std::lock_guard<std::mutex> lock(epMu_);
    endpoints_.push_back(ep);
    return ep;
}

void UsbipAudioServer::RemoveEndpoint(const std::shared_ptr<VirtualAudioEndpoint>& ep) {
    if (!ep) {
        return;
    }
    ep->CloseActiveSocket();
    std::lock_guard<std::mutex> lock(epMu_);
    endpoints_.erase(
        std::remove(endpoints_.begin(), endpoints_.end(), ep),
        endpoints_.end());
}

std::vector<std::shared_ptr<VirtualAudioEndpoint>> UsbipAudioServer::SnapshotEndpoints() {
    std::lock_guard<std::mutex> lock(epMu_);
    return endpoints_;
}

std::shared_ptr<VirtualAudioEndpoint> UsbipAudioServer::FindEndpointByBusId(const std::string& busId) {
    std::lock_guard<std::mutex> lock(epMu_);
    for (const auto& ep : endpoints_) {
        if (ep && ep->BusId() == busId) {
            return ep;
        }
    }
    return nullptr;
}

void UsbipAudioServer::AcceptLoop() {
    while (!stopRequested_.load()) {
        SOCKET ls = static_cast<SOCKET>(listenSock_);
        if (ls == INVALID_SOCKET) {
            break;
        }
        SOCKET client = accept(ls, nullptr, nullptr);
        if (client == INVALID_SOCKET) {
            break;
        }
        BOOL noDelay = TRUE;
        setsockopt(client, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
        std::thread([this, client]() {
            HandleClient(static_cast<uintptr_t>(client));
        }).detach();
    }
}

void UsbipAudioServer::HandleClient(uintptr_t sockVal) {
    SOCKET s = static_cast<SOCKET>(sockVal);

    DWORD timeoutMs = 15000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    uint8_t opHdr[8]{};
    if (!RecvExact(s, opHdr, sizeof(opHdr))) {
        closesocket(s);
        return;
    }

    uint16_t ver = ReadU16BE(opHdr + 0);
    uint16_t code = ReadU16BE(opHdr + 2);
    if (ver != kUsbipProtocolVersion) {
        closesocket(s);
        return;
    }

    if (code == kOpReqDevlist) {
        auto eps = SnapshotEndpoints();
        std::vector<uint8_t> reply(12, 0);
        WriteU16BE(reply.data() + 0, kUsbipProtocolVersion);
        WriteU16BE(reply.data() + 2, kOpRepDevlist);
        WriteU32BE(reply.data() + 4, 0u);
        WriteU32BE(reply.data() + 8, static_cast<uint32_t>(eps.size()));
        for (const auto& ep : eps) {
            ep->FillUsbDeviceRecord(reply);
            // 2 interfaces: AudioControl (01/01/00), AudioStreaming (01/02/00)
            const uint8_t ifaces[8] = { 0x01u, 0x01u, 0x00u, 0x00u, 0x01u, 0x02u, 0x00u, 0x00u };
            reply.insert(reply.end(), ifaces, ifaces + sizeof(ifaces));
        }
        SendAll(s, reply.data(), reply.size());
        closesocket(s);
        return;
    }

    if (code != kOpReqImport) {
        closesocket(s);
        return;
    }

    char busRaw[33]{};
    if (!RecvExact(s, busRaw, 32)) {
        closesocket(s);
        return;
    }
    busRaw[32] = '\0';
    std::string busId(busRaw);

    auto ep = FindEndpointByBusId(busId);
    if (!ep) {
        uint8_t errRep[8]{};
        WriteU16BE(errRep + 0, kUsbipProtocolVersion);
        WriteU16BE(errRep + 2, kOpRepImport);
        WriteU32BE(errRep + 4, 1u);
        SendAll(s, errRep, sizeof(errRep));
        closesocket(s);
        return;
    }

    ep->SetActiveSocket(sockVal);

    std::vector<uint8_t> impRep(8, 0);
    WriteU16BE(impRep.data() + 0, kUsbipProtocolVersion);
    WriteU16BE(impRep.data() + 2, kOpRepImport);
    WriteU32BE(impRep.data() + 4, 0u);
    ep->FillUsbDeviceRecord(impRep);
    if (!SendAll(s, impRep.data(), impRep.size())) {
        ep->CloseActiveSocket();
        return;
    }

    // Remove recv timeout once imported so idle URBs block cleanly.
    timeoutMs = 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    struct TimedReply {
        uint32_t seqnum = 0;
        LONGLONG completeTick = 0;
        std::vector<uint8_t> bytes;
    };

    std::mutex queueMu;
    std::condition_variable queueCv;
    std::deque<TimedReply> queue;
    std::atomic<bool> connClosing{ false };
    std::mutex sendMu;

    LARGE_INTEGER qpcFreq{};
    QueryPerformanceFrequency(&qpcFreq);
    LONGLONG isoNextTick = 0;

    std::thread pacer([&]() {
        bool highRes = false;
        while (true) {
            TimedReply item;
            {
                std::unique_lock<std::mutex> lock(queueMu);
                queueCv.wait(lock, [&]() { return connClosing.load() || !queue.empty(); });
                if (connClosing.load() && queue.empty()) {
                    break;
                }
                item = std::move(queue.front());
                queue.pop_front();
            }

            if (!highRes) {
                highRes = (timeBeginPeriod(1) == TIMERR_NOERROR);
            }

            if (item.completeTick > 0 && qpcFreq.QuadPart > 0) {
                LARGE_INTEGER now{};
                QueryPerformanceCounter(&now);
                double waitMs = static_cast<double>(item.completeTick - now.QuadPart) * 1000.0 /
                    static_cast<double>(qpcFreq.QuadPart);
                if (waitMs >= 2.0 && waitMs <= 100.0) {
                    Sleep(static_cast<DWORD>(waitMs - 1.0));
                }
                while (!connClosing.load()) {
                    QueryPerformanceCounter(&now);
                    if (now.QuadPart >= item.completeTick) {
                        break;
                    }
                    Sleep(0);
                }
            }

            std::lock_guard<std::mutex> slock(sendMu);
            if (!SendAll(s, item.bytes.data(), item.bytes.size())) {
                connClosing.store(true);
                break;
            }
        }
        if (highRes) {
            timeEndPeriod(1);
        }
    });

    while (!stopRequested_.load() && !connClosing.load()) {
        uint8_t hdr[48]{};
        if (!RecvExact(s, hdr, sizeof(hdr))) {
            break;
        }

        uint32_t cmd = ReadU32BE(hdr + 0);
        uint32_t seqnum = ReadU32BE(hdr + 4);
        uint32_t direction = ReadU32BE(hdr + 12);
        uint32_t endpoint = ReadU32BE(hdr + 16);

        if (cmd == kCmdUnlink) {
            uint32_t unlinkSeq = ReadU32BE(hdr + 20);
            bool foundQueued = false;
            {
                std::lock_guard<std::mutex> lock(queueMu);
                for (auto it = queue.begin(); it != queue.end(); ++it) {
                    if (it->seqnum == unlinkSeq) {
                        queue.erase(it);
                        foundQueued = true;
                        break;
                    }
                }
            }
            if (foundQueued) {
                auto killed = BuildRetSubmitFrame(
                    unlinkSeq, kStatusConnReset, 0u, 0u, kNoIsoPackets, 0u, nullptr, 0u, nullptr, 0u);
                std::lock_guard<std::mutex> slock(sendMu);
                SendAll(s, killed.data(), killed.size());
            }
            auto unlinkRep = BuildRetUnlinkFrame(seqnum, foundQueued ? kStatusConnReset : 0);
            std::lock_guard<std::mutex> slock(sendMu);
            if (!SendAll(s, unlinkRep.data(), unlinkRep.size())) {
                break;
            }
            continue;
        }

        if (cmd != kCmdSubmit) {
            break;
        }

        uint32_t xferLen = ReadU32BE(hdr + 24);
        uint32_t startFrame = ReadU32BE(hdr + 28);
        uint32_t numPackets = ReadU32BE(hdr + 32);

        if (xferLen > 1024u * 1024u) {
            break;
        }

        std::vector<uint8_t> outPayload;
        if (direction == kDirOut && xferLen > 0) {
            outPayload.resize(xferLen);
            if (!RecvExact(s, outPayload.data(), outPayload.size())) {
                break;
            }
        }

        bool isIso = (numPackets != kNoIsoPackets && numPackets > 0);
        if (isIso && numPackets > 2048u) {
            break;
        }

        std::vector<uint8_t> isoDescs;
        if (isIso) {
            isoDescs.resize(static_cast<size_t>(numPackets) * 16u);
            if (!RecvExact(s, isoDescs.data(), isoDescs.size())) {
                break;
            }
        }

        if (endpoint == 0u) {
            Uac1ControlSetup setup{};
            std::vector<uint8_t> inData;
            int32_t status = kStatusInvalid;
            if (Uac1ParseSetup(hdr + 40, 8u, &setup)) {
                ep->HandleControlSetup(
                    setup,
                    outPayload.empty() ? nullptr : outPayload.data(),
                    outPayload.size(),
                    inData,
                    status);
            }
            if (inData.size() > xferLen) {
                inData.resize(xferLen);
            }
            uint32_t actual = 0;
            if (status == kStatusOk) {
                actual = (direction == kDirOut)
                    ? static_cast<uint32_t>(outPayload.size())
                    : static_cast<uint32_t>(inData.size());
            }
            const uint8_t* replyBytes = (direction == kDirIn && status == kStatusOk && !inData.empty())
                ? inData.data() : nullptr;
            size_t replyLen = replyBytes ? inData.size() : 0u;
            auto rep = BuildRetSubmitFrame(
                seqnum, status, actual, 0u, kNoIsoPackets, 0u, replyBytes, replyLen, nullptr, 0u);
            std::lock_guard<std::mutex> slock(sendMu);
            if (!SendAll(s, rep.data(), rep.size())) {
                break;
            }
            continue;
        }

        if (endpoint == 1u && direction == kDirOut) {
            size_t actual = 0;
            if (isIso) {
                for (uint32_t i = 0; i < numPackets; ++i) {
                    uint8_t* d = isoDescs.data() + (i * 16u);
                    uint32_t off = ReadU32BE(d + 0);
                    uint32_t pktLen = ReadU32BE(d + 4);
                    uint32_t written = 0;
                    if (off < outPayload.size()) {
                        uint32_t avail = static_cast<uint32_t>(outPayload.size() - off);
                        uint32_t take = (pktLen < avail) ? pktLen : avail;
                        ep->WritePlaybackIso(outPayload.data() + off, take);
                        written = take;
                        actual += take;
                    }
                    WriteU32BE(d + 8, written); // actual_length
                    WriteU32BE(d + 12, 0u);     // status = OK
                }
            } else if (!outPayload.empty()) {
                ep->WritePlaybackIso(outPayload.data(), outPayload.size());
                actual = outPayload.size();
            }

            uint32_t framesMs = isIso ? numPackets : 1u;
            LONGLONG dueTick = 0;
            if (qpcFreq.QuadPart > 0) {
                LARGE_INTEGER now{};
                QueryPerformanceCounter(&now);
                LONGLONG minTick = now.QuadPart - (qpcFreq.QuadPart / 25); // cap lag at 40 ms
                if (isoNextTick < minTick) {
                    isoNextTick = now.QuadPart;
                }
                isoNextTick += (qpcFreq.QuadPart * static_cast<LONGLONG>(framesMs)) / 1000LL;
                dueTick = isoNextTick;
            }

            TimedReply tr;
            tr.seqnum = seqnum;
            tr.completeTick = dueTick;
            tr.bytes = BuildRetSubmitFrame(
                seqnum,
                kStatusOk,
                static_cast<uint32_t>(actual),
                isIso ? startFrame : 0u,
                isIso ? numPackets : kNoIsoPackets,
                0u,
                nullptr,
                0u,
                isIso ? isoDescs.data() : nullptr,
                isoDescs.size());

            {
                std::lock_guard<std::mutex> lock(queueMu);
                queue.push_back(std::move(tr));
            }
            queueCv.notify_one();
            continue;
        }

        auto pipeErr = BuildRetSubmitFrame(
            seqnum, kStatusPipe, 0u, 0u, kNoIsoPackets, 0u, nullptr, 0u, nullptr, 0u);
        std::lock_guard<std::mutex> slock(sendMu);
        if (!SendAll(s, pipeErr.data(), pipeErr.size())) {
            break;
        }
    }

    connClosing.store(true);
    queueCv.notify_all();
    if (pacer.joinable()) {
        pacer.join();
    }
    ep->CloseActiveSocket();
}
