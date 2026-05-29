cat << 'EOF' > /opt/Opencv_socket_server_client/web_server.cpp
#include "web_server.hpp"
#include "httplib.h"

#include <chrono>
#include <iostream>

WebServer::WebServer(int port, std::string static_dir)
    : port_(port), static_dir_(std::move(static_dir)),
      svr_(std::make_unique<httplib::Server>()) {}

WebServer::~WebServer() { Stop(); }

void WebServer::Start() {
    RegisterRoutes();
    running_.store(true);
    server_thread_ = std::thread([this]() {
        std::cout << "[web] dashboard sur http://<IP_VM>:" << port_ << "/" << std::endl;
        svr_->listen("0.0.0.0", port_);
    });
}

void WebServer::Stop() {
    if (!running_.exchange(false)) return;
    if (svr_) svr_->stop();
    frame_cv_.notify_all();
    audio_cv_.notify_all();
    if (server_thread_.joinable()) server_thread_.join();
}

void WebServer::PublishFrame(const std::vector<uint8_t>& jpeg_bytes) {
    {
        std::lock_guard<std::mutex> lk(frame_mutex_);
        latest_jpeg_ = jpeg_bytes;
        ++frame_seq_;
    }
    frame_cv_.notify_all();
}

void WebServer::PublishAudioChunk(const std::vector<uint8_t>& pcm_bytes) {
    {
        std::lock_guard<std::mutex> lk(audio_mutex_);
        ++audio_head_seq_;
        audio_chunks_.emplace_back(audio_head_seq_, pcm_bytes);
        while (audio_chunks_.size() > MAX_AUDIO_CHUNKS) {
            audio_chunks_.pop_front();
        }
    }
    audio_cv_.notify_all();
}

void WebServer::SetCommandSender(CommandSender sender) { command_sender_ = std::move(sender); }
void WebServer::SetGpsProvider(GpsProvider provider)   { gps_provider_   = std::move(provider); }

void WebServer::RegisterRoutes() {
    svr_->set_mount_point("/", static_dir_);

    // ─── MJPEG vidéo ───
    svr_->Get("/stream", [this](const httplib::Request&, httplib::Response& res) {
        res.set_header("Cache-Control", "no-cache, no-store");
        res.set_header("Connection", "close");
        res.set_header("Access-Control-Allow-Origin", "*");

        uint64_t client_last_seq = 0;
        res.set_content_provider(
            "multipart/x-mixed-replace; boundary=frame",
            [this, client_last_seq](size_t, httplib::DataSink &sink) mutable {
                std::vector<uint8_t> frame;
                {
                    std::unique_lock<std::mutex> lk(frame_mutex_);
                    frame_cv_.wait_for(lk, std::chrono::seconds(5), [&] {
                        return frame_seq_ != client_last_seq || !running_.load();
                    });
                    if (!running_.load()) { sink.done(); return false; }
                    if (frame_seq_ == client_last_seq) return true;
                    client_last_seq = frame_seq_;
                    frame = latest_jpeg_;
                }
                std::string h = "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: "
                              + std::to_string(frame.size()) + "\r\n\r\n";
                if (!sink.write(h.data(), h.size())) return false;
                if (!sink.write(reinterpret_cast<const char*>(frame.data()), frame.size())) return false;
                if (!sink.write("\r\n", 2)) return false;
                return true;
            }, [](bool){});
    });

    // ─── PCM audio (stream HTTP chunked) ───
    svr_->Get("/audio.pcm", [this](const httplib::Request&, httplib::Response& res) {
        res.set_header("Cache-Control", "no-cache, no-store");
        res.set_header("Connection", "close");
        res.set_header("Access-Control-Allow-Origin", "*");

        uint64_t client_last_seq = 0;
        res.set_content_provider(
            "application/octet-stream",
            [this, client_last_seq](size_t, httplib::DataSink &sink) mutable {
                std::vector<std::vector<uint8_t>> to_send;
                {
                    std::unique_lock<std::mutex> lk(audio_mutex_);
                    audio_cv_.wait_for(lk, std::chrono::seconds(5), [&] {
                        return audio_head_seq_ > client_last_seq || !running_.load();
                    });
                    if (!running_.load()) { sink.done(); return false; }

                    // Récupère tous les chunks plus récents que client_last_seq
                    for (auto& kv : audio_chunks_) {
                        if (kv.first > client_last_seq) {
                            to_send.push_back(kv.second);
                            client_last_seq = kv.first;
                        }
                    }
                    if (to_send.empty()) return true;  // timeout, continue
                }
                // Écriture hors lock → ne bloque pas les publishers
                for (auto& chunk : to_send) {
                    if (!sink.write(reinterpret_cast<const char*>(chunk.data()),
                                    chunk.size())) {
                        return false;  // viewer parti
                    }
                }
                return true;
            }, [](bool){});
    });

    svr_->Get("/healthz", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("ok\n", "text/plain");
    });

    // ─── Commandes (POST) ───
    auto send_cmd = [this](uint32_t cmd_id, httplib::Response& res, const std::string& name) {
        if (!command_sender_) { res.status = 503; res.set_content("{\"ok\":false}", "application/json"); return; }
        bool ok = command_sender_(cmd_id);
        std::cout << "[web] /api/cmd/" << name << " → " << (ok ? "OK" : "FAIL") << std::endl;
        res.set_content(ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"no_client\"}",
                        "application/json");
    };
    svr_->Post("/api/cmd/flip",  [this, send_cmd](const httplib::Request&, httplib::Response& res) { send_cmd(1, res, "flip"); });
    svr_->Post("/api/cmd/torch", [this, send_cmd](const httplib::Request&, httplib::Response& res) { send_cmd(2, res, "torch"); });

    // ─── GPS ───
    svr_->Get("/api/gps", [this](const httplib::Request&, httplib::Response& res) {
        res.set_header("Access-Control-Allow-Origin", "*");
        res.set_header("Cache-Control", "no-cache");
        if (!gps_provider_) { res.set_content("{\"valid\":false}", "application/json"); return; }
        res.set_content(gps_provider_(), "application/json");
    });
}
EOF