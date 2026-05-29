cat << 'EOF' > /opt/Opencv_socket_server_client/socket_server.hpp
#ifndef SOCKET_SERVER_HPP
#define SOCKET_SERVER_HPP

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <sstream>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <sys/socket.h>
#include <netinet/in.h>
#include <opencv2/core.hpp>

class WebServer;

/// Type de message reçu (dispatch dans la boucle principale)
enum class RecvResult {
    OK_IMAGE,      // frame JPEG décodée dans image_out
    OK_GPS,        // GPS update stockée en interne (cf. GetLatestGps)
    OK_OTHER,      // type inconnu mais lecture OK → ignorer
    DISCONNECTED  // socket fermée ou erreur
};

/// État GPS stocké côté serveur
struct GpsFix {
    double  lat = 0.0;
    double  lon = 0.0;
    int64_t ts_ms = 0;   // timestamp mobile (millis epoch)
    bool    valid = false;
};

class SocketServer {
 public:
  SocketServer(int port, std::string out_path);

  void ConnectToNetwork();
  bool AcceptNextClient();
  void DisconnectClient();

  /// Lit un message typé du client (frame JPEG ou GPS update).
  /// image_out n'est rempli QUE si le retour est OK_IMAGE.
  RecvResult ReceiveMessage(cv::Mat& image_out);

  void WriteImage(cv::Mat& image);
  int GetWidth();
  int GetHeight();

  void SetWebServer(WebServer* w) { web_server_ = w; }

  bool SendCommand(uint32_t cmd_id);

  /// Récupère la dernière position GPS reçue (thread-safe).
  GpsFix GetLatestGps() const;

 private:
  // Lit exactement n octets ou retourne false (socket morte)
  bool RecvExact(void* buf, size_t n);

  cv::Size2i image_dims_;
  struct sockaddr_in server_addr_;
  struct sockaddr_in client_addr_;
  std::string pic_filename_;
  std::string out_path_;
  socklen_t client_len_;
  size_t server_addr_size_;
  int port_;
  int pic_count_;
  int sock_fdesc_init_;
  int sock_fdesc_conn_;

  WebServer* web_server_ = nullptr;
  std::mutex send_mutex_;

  // GPS — accédé depuis le thread principal (write) et HTTP worker (read)
  mutable std::mutex gps_mutex_;
  GpsFix gps_;
};

#endif
EOF