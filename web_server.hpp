cat << 'EOF' > /opt/Opencv_socket_server_client/web_server.hpp
#ifndef WEB_SERVER_HPP
#define WEB_SERVER_HPP

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace httplib { class Server; }

class WebServer {
 public:
    using CommandSender = std::function<bool(uint32_t)>;
    using GpsProvider   = std::function<std::string()>;

    WebServer(int port, std::string static_dir);
    ~WebServer();

    void Start();
    void Stop();

    void PublishFrame(const std::vector<uint8_t>& jpeg_bytes);

    /// Publie un chunk audio PCM 16-bit signed LE 16 kHz mono vers les viewers
    /// connectés à /audio.pcm. Garde jusqu'à MAX_AUDIO_CHUNKS récents dans le
    /// buffer pour qu'un nouveau viewer puisse récupérer ~2s d'historique
    /// (sans saturer la mémoire si un client se déconnecte sale).
    void PublishAudioChunk(const std::vector<uint8_t>& pcm_bytes);

    void SetCommandSender(CommandSender sender);
    void SetGpsProvider(GpsProvider provider);

 private:
    void RegisterRoutes();

    int port_;
    std::string static_dir_;
    std::unique_ptr<httplib::Server> svr_;
    std::thread server_thread_;
    std::atomic<bool> running_{false};

    // ─── Vidéo MJPEG ───
    std::mutex frame_mutex_;
    std::condition_variable frame_cv_;
    std::vector<uint8_t> latest_jpeg_;
    uint64_t frame_seq_ = 0;

    // ─── Audio PCM (ring buffer numéroté) ───
    static constexpr size_t MAX_AUDIO_CHUNKS = 10;  // ~2s de buffer
    std::mutex audio_mutex_;
    std::condition_variable audio_cv_;
    std::deque<std::pair<uint64_t, std::vector<uint8_t>>> audio_chunks_;
    uint64_t audio_head_seq_ = 0;

    CommandSender command_sender_;
    GpsProvider   gps_provider_;
};

#endif
EOF