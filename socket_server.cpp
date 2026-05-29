cat << 'EOF' > /opt/Opencv_socket_server_client/socket_server.cpp
#include "socket_server.hpp"
#include "web_server.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <opencv2/imgcodecs.hpp>
#include <sstream>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace fs = std::filesystem;

static constexpr int MAX_KEPT = 5;
static constexpr int32_t MAX_PAYLOAD_BYTES = 10 * 1024 * 1024;

static constexpr uint8_t MSG_TYPE_JPEG  = 0x01;
static constexpr uint8_t MSG_TYPE_GPS   = 0x02;
static constexpr uint8_t MSG_TYPE_AUDIO = 0x03;

SocketServer::SocketServer(int port, std::string out_path) :
    image_dims_(cv::Size2i(0, 0)),
    out_path_(out_path),
    client_len_(0),
    server_addr_size_(sizeof(server_addr_)),
    port_(port),
    pic_count_(0),
    sock_fdesc_init_(-1),
    sock_fdesc_conn_(-1) {
    client_len_ = server_addr_size_;
}

void SocketServer::ConnectToNetwork() {
    try {
        if (fs::exists(out_path_)) {
            int removed = 0;
            for (const auto& entry : fs::directory_iterator(out_path_)) {
                if (entry.path().extension() == ".jpg") {
                    fs::remove(entry.path());
                    ++removed;
                }
            }
            std::cout << "Dossier " << out_path_ << " nettoyé (" << removed << ")." << std::endl;
        } else {
            fs::create_directories(out_path_);
        }
    } catch (const std::exception& e) {
        std::cerr << "WARN: " << e.what() << std::endl;
    }

    sock_fdesc_init_ = socket(AF_INET, SOCK_STREAM, 0);
    if (sock_fdesc_init_ == -1) { perror("socket()"); exit(1); }

    int opt = 1;
    setsockopt(sock_fdesc_init_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    memset((char*)&server_addr_, 0, server_addr_size_);
    server_addr_.sin_family      = AF_INET;
    server_addr_.sin_addr.s_addr = INADDR_ANY;
    server_addr_.sin_port        = htons(port_);

    if (bind(sock_fdesc_init_, (struct sockaddr*)&server_addr_, server_addr_size_) == -1) {
        perror("bind()"); close(sock_fdesc_init_); exit(1);
    }
    if (listen(sock_fdesc_init_, 5) == -1) {
        perror("listen()"); close(sock_fdesc_init_); exit(1);
    }
}

bool SocketServer::AcceptNextClient() {
    DisconnectClient();
    std::cout << "En attente d'un client sur le port " << port_ << "..." << std::endl;
    sock_fdesc_conn_ = accept(sock_fdesc_init_,
                              (struct sockaddr*)&client_addr_, &client_len_);
    if (sock_fdesc_conn_ == -1) {
        perror("accept()");
        sock_fdesc_conn_ = -1;
        return false;
    }
    std::cout << "Client connecté !" << std::endl;
    pic_count_ = 0;
    return true;
}

void SocketServer::DisconnectClient() {
    std::lock_guard<std::mutex> lk(send_mutex_);
    if (sock_fdesc_conn_ > 0) {
        close(sock_fdesc_conn_);
        sock_fdesc_conn_ = -1;
    }
}

bool SocketServer::RecvExact(void* buf, size_t n) {
    if (sock_fdesc_conn_ < 0) return false;
    auto* p = static_cast<uint8_t*>(buf);
    size_t got = 0;
    while (got < n) {
        ssize_t k = recv(sock_fdesc_conn_, p + got, n - got, 0);
        if (k <= 0) return false;
        got += k;
    }
    return true;
}

RecvResult SocketServer::ReceiveMessage(cv::Mat& image_out) {
    image_out = cv::Mat();
    if (sock_fdesc_conn_ < 0) return RecvResult::DISCONNECTED;

    uint8_t type = 0;
    if (!RecvExact(&type, 1)) return RecvResult::DISCONNECTED;

    int32_t size = 0;
    if (!RecvExact(&size, sizeof(size))) return RecvResult::DISCONNECTED;
    if (size <= 0 || size > MAX_PAYLOAD_BYTES) {
        std::cerr << "Taille invalide (" << size << "), désync." << std::endl;
        return RecvResult::DISCONNECTED;
    }

    std::vector<uint8_t> payload(size);
    if (!RecvExact(payload.data(), size)) return RecvResult::DISCONNECTED;

    switch (type) {
        case MSG_TYPE_JPEG: {
            if (web_server_) web_server_->PublishFrame(payload);
            image_out = cv::imdecode(payload, cv::IMREAD_COLOR);
            if (image_out.empty()) {
                std::cerr << "imdecode JPEG échoué." << std::endl;
                return RecvResult::OK_OTHER;
            }
            std::ostringstream oss;
            oss << out_path_ << "/pic_" << (pic_count_ % MAX_KEPT) << ".jpg";
            pic_count_++;
            pic_filename_ = oss.str();
            return RecvResult::OK_IMAGE;
        }

        case MSG_TYPE_GPS: {
            std::string s(payload.begin(), payload.end());
            double lat = 0, lon = 0;
            long long ts = 0;
            if (sscanf(s.c_str(), "%lf,%lf,%lld", &lat, &lon, &ts) >= 2) {
                std::lock_guard<std::mutex> lk(gps_mutex_);
                gps_.lat = lat;
                gps_.lon = lon;
                gps_.ts_ms = ts;
                gps_.valid = true;
                std::cout << "[gps] " << lat << ", " << lon << std::endl;
            } else {
                std::cerr << "[gps] payload invalide : " << s << std::endl;
            }
            return RecvResult::OK_GPS;
        }

        case MSG_TYPE_AUDIO: {
            // PCM 16-bit signed LE 16 kHz mono → relayé tel quel au WebServer
            // pour broadcast vers les viewers /audio.pcm
            if (web_server_) web_server_->PublishAudioChunk(payload);
            return RecvResult::OK_OTHER;  // pas d'image à écrire
        }

        default:
            std::cerr << "Type inconnu : 0x" << std::hex << (int)type << std::dec
                      << " (size=" << size << "), ignoré." << std::endl;
            return RecvResult::OK_OTHER;
    }
}

void SocketServer::WriteImage(cv::Mat& image) {
    if (image.empty()) return;
    if (!cv::imwrite(pic_filename_, image)) {
        std::cerr << "imwrite échoué : " << pic_filename_ << std::endl;
    }
}

int SocketServer::GetWidth()  { return image_dims_.width; }
int SocketServer::GetHeight() { return image_dims_.height; }

bool SocketServer::SendCommand(uint32_t cmd_id) {
    std::lock_guard<std::mutex> lk(send_mutex_);
    if (sock_fdesc_conn_ <= 0) return false;
    ssize_t n = send(sock_fdesc_conn_, &cmd_id, sizeof(cmd_id), MSG_NOSIGNAL);
    return n == (ssize_t)sizeof(cmd_id);
}

GpsFix SocketServer::GetLatestGps() const {
    std::lock_guard<std::mutex> lk(gps_mutex_);
    return gps_;
}
EOF