cat << 'EOF' > /opt/Opencv_socket_server_client/main.cpp
#include "socket_server.hpp"
#include "web_server.hpp"
#include <chrono>
#include <iostream>
#include <sstream>
#include <thread>

int main() {
    const int recv_port  = 5005;
    const int web_port   = 8080;
    const std::string out_path   = "/opt/edge";
    const std::string static_dir = "/opt/Opencv_socket_server_client/static";

    WebServer web(web_port, static_dir);
    web.Start();

    SocketServer server(recv_port, out_path);
    server.SetWebServer(&web);
    web.SetCommandSender([&server](uint32_t cmd_id) { return server.SendCommand(cmd_id); });

    // GPS provider : assemble du JSON à la demande depuis l'état serveur.
    web.SetGpsProvider([&server]() {
        GpsFix g = server.GetLatestGps();
        std::ostringstream oss;
        oss << "{\"valid\":" << (g.valid ? "true" : "false")
            << ",\"lat\":" << g.lat
            << ",\"lon\":" << g.lon
            << ",\"ts_ms\":" << g.ts_ms << "}";
        return oss.str();
    });

    server.ConnectToNetwork();

    while (true) {
        if (!server.AcceptNextClient()) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            continue;
        }
        while (true) {
            cv::Mat img;
            RecvResult r = server.ReceiveMessage(img);
            if (r == RecvResult::DISCONNECTED) {
                std::cout << "── Client parti, en attente du prochain ──" << std::endl;
                server.DisconnectClient();
                break;
            }
            if (r == RecvResult::OK_IMAGE) {
                server.WriteImage(img);
            }
            // OK_GPS et OK_OTHER : déjà géré ou ignoré
        }
    }

    web.Stop();
    return 0;
}
EOF