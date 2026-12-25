// WebMonitor: shows what happens on a web page and passes the keyboard on.
//
// A small HTTP server (own, non-real-time thread, bound to localhost) serves
//   /                         the page (web/index.html)
//   /state?wx=..&wy=..&wz=..  the current state as JSON; the query carries the
//                             body rate the page asks for [rad/s]
//   /do?a=<action>            level | reset | perturb | toggle_a | toggle_b | gains&kp=..&ki=..
//
// The component itself runs at a low rate without real-time priority: it
// copies the newest data from its ports into a snapshot for the server, and
// carries out the actions the page asked for. The real-time components never
// touch a socket or a lock.

#include <rtt/Port.hpp>
#include <rtt/Component.hpp>
#include <rtt/OperationCaller.hpp>
#include <rtt/Property.hpp>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "common.hpp"

namespace imu_ahrs {

class WebMonitor : public RTT::TaskContext {
    RTT::InputPort<BodyState> body_port_;
    RTT::InputPort<ImuSample> imu_a_port_, imu_b_port_;
    RTT::InputPort<AttitudeEstimate> estimate_port_;
    RTT::InputPort<CycleStatus> status_body_port_, status_a_port_, status_b_port_, status_ahrs_port_;
    RTT::OutputPort<RateCommand> command_port_;

    std::string bind_address_, web_root_;
    int port_;

    /** What the server thread hands out; guarded by mutex_. */
    struct Snapshot {
        BodyState body;
        ImuSample imu_a, imu_b;
        AttitudeEstimate estimate;
        CycleStatus status_body, status_a, status_b, status_ahrs, status_monitor;
        bool a_running, b_running;
        double kp, ki;
    } snapshot_, work_;
    std::mutex mutex_;

    // requests from the page, set by the server thread
    std::atomic<double> cmd_x_, cmd_y_, cmd_z_, cmd_stamp_;
    std::atomic<int> do_level_, do_reset_, do_perturb_, do_toggle_a_, do_toggle_b_, do_gains_;
    std::atomic<double> new_kp_, new_ki_;

    std::thread server_;
    std::atomic<bool> serving_;
    int listen_fd_;
    CycleStats stats_;

    // ---------------------------------------------------------------- HTTP

    static double queryNumber(const std::string& query, const char* key, double fallback)
    {
        std::string k = std::string(key) + "=";
        size_t pos = 0;
        while ((pos = query.find(k, pos)) != std::string::npos) {
            if (pos == 0 || query[pos - 1] == '&' || query[pos - 1] == '?') {
                char* end = 0;
                const char* start = query.c_str() + pos + k.size();
                double v = std::strtod(start, &end);
                return (end != start && std::isfinite(v)) ? v : fallback;
            }
            pos += k.size();
        }
        return fallback;
    }

    static void respond(int fd, const char* status, const char* type, const std::string& body)
    {
        char head[256];
        int n = std::snprintf(head, sizeof(head),
            "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
            "Cache-Control: no-store\r\nConnection: close\r\n\r\n", status, type, body.size());
        std::string out(head, n);
        out += body;
        size_t sent = 0;
        while (sent < out.size()) {
            ssize_t r = ::send(fd, out.data() + sent, out.size() - sent, MSG_NOSIGNAL);
            if (r <= 0) break;
            sent += r;
        }
    }

    static void rpy(const Quaternion& q, double out[3])
    {
        // roll about the forward axis (right wing down is positive), pitch with
        // nose up positive, yaw with a left turn positive; all in degrees
        out[0] = std::atan2(2 * (q.w * q.x + q.y * q.z), 1 - 2 * (q.x * q.x + q.y * q.y)) / DEG;
        double s = 2 * (q.w * q.y - q.z * q.x);
        out[1] = -std::asin(s > 1 ? 1 : (s < -1 ? -1 : s)) / DEG;
        out[2] = std::atan2(2 * (q.w * q.z + q.x * q.y), 1 - 2 * (q.y * q.y + q.z * q.z)) / DEG;
    }

    static void appendVec(std::ostringstream& o, const char* key, const Vector3& v, double scale = 1.0)
    {
        o << "\"" << key << "\":[" << scale * v.x << "," << scale * v.y << "," << scale * v.z << "]";
    }
    static void appendAttitude(std::ostringstream& o, const Quaternion& q)
    {
        double e[3];
        rpy(q, e);
        o << "\"q\":[" << q.w << "," << q.x << "," << q.y << "," << q.z << "],"
          << "\"rpy\":[" << e[0] << "," << e[1] << "," << e[2] << "]";
    }
    static void appendStatus(std::ostringstream& o, const char* key, const CycleStatus& s)
    {
        o << "\"" << key << "\":{\"nominal_hz\":" << s.nominal_hz << ",\"hz\":" << s.measured_hz
          << ",\"jitter_us\":" << s.max_jitter_us << ",\"scheduler\":" << s.scheduler
          << ",\"priority\":" << s.priority << "}";
    }

    std::string stateJson()
    {
        Snapshot s;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            s = snapshot_;
        }
        std::ostringstream o;
        char stamp[32];
        std::snprintf(stamp, sizeof(stamp), "%.4f", s.body.stamp);
        o.precision(7);
        o << "{\"t\":" << stamp << ",";
        o << "\"truth\":{"; appendAttitude(o, s.body.attitude); o << ","; appendVec(o, "rate_dps", s.body.rate, 1 / DEG); o << "},";
        o << "\"estimate\":{"; appendAttitude(o, s.estimate.attitude); o << ",";
        appendVec(o, "gyro_bias_dps", s.estimate.gyro_bias, 1 / DEG);
        o << ",\"gyro_source\":" << s.estimate.gyro_source << ",\"updates\":" << s.estimate.updates << "},";
        o << "\"error_deg\":" << angleBetween(s.body.attitude, s.estimate.attitude) / DEG << ",";
        const ImuSample* imu[2] = { &s.imu_a, &s.imu_b };
        const char* names[2] = { "imu_a", "imu_b" };
        const bool running[2] = { s.a_running, s.b_running };
        for (int i = 0; i < 2; ++i) {
            o << "\"" << names[i] << "\":{\"running\":" << (running[i] ? "true" : "false")
              << ",\"seq\":" << imu[i]->seq << ",\"has_mag\":" << (imu[i]->has_mag ? "true" : "false") << ",";
            appendVec(o, "gyro_dps", imu[i]->gyro, 1 / DEG); o << ",";
            appendVec(o, "accel", imu[i]->accel); o << ",";
            appendVec(o, "mag_ut", imu[i]->mag); o << ",";
            appendVec(o, "true_gyro_bias_dps", imu[i]->true_gyro_bias, 1 / DEG); o << "},";
        }
        o << "\"timing\":{"; appendStatus(o, "body", s.status_body); o << ",";
        appendStatus(o, "imu_a", s.status_a); o << ","; appendStatus(o, "imu_b", s.status_b); o << ",";
        appendStatus(o, "ahrs", s.status_ahrs); o << ","; appendStatus(o, "monitor", s.status_monitor); o << "},";
        o << "\"gains\":{\"kp\":" << s.kp << ",\"ki\":" << s.ki << "}}";
        return o.str();
    }

    void handle(int fd)
    {
        char buf[2048];
        ssize_t n = ::recv(fd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) return;
        buf[n] = 0;
        // request line: GET <target> HTTP/1.1
        if (std::strncmp(buf, "GET ", 4) != 0) { respond(fd, "405 Method Not Allowed", "text/plain", "GET only\n"); return; }
        char* end = std::strchr(buf + 4, ' ');
        if (!end) { respond(fd, "400 Bad Request", "text/plain", "bad request\n"); return; }
        std::string target(buf + 4, end);
        std::string path = target.substr(0, target.find('?'));
        std::string query = target.find('?') == std::string::npos ? "" : target.substr(target.find('?'));

        if (path == "/state") {
            if (query.find("wx=") != std::string::npos) {
                cmd_x_ = queryNumber(query, "wx", 0);
                cmd_y_ = queryNumber(query, "wy", 0);
                cmd_z_ = queryNumber(query, "wz", 0);
                cmd_stamp_ = now();
            }
            respond(fd, "200 OK", "application/json", stateJson());
        } else if (path == "/do") {
            size_t a = query.find("a=");
            std::string action = a == std::string::npos ? "" : query.substr(a + 2, query.find('&', a) - a - 2);
            if (action == "level") ++do_level_;
            else if (action == "reset") ++do_reset_;
            else if (action == "perturb") ++do_perturb_;
            else if (action == "toggle_a") ++do_toggle_a_;
            else if (action == "toggle_b") ++do_toggle_b_;
            else if (action == "gains") {
                new_kp_ = queryNumber(query, "kp", -1);
                new_ki_ = queryNumber(query, "ki", -1);
                ++do_gains_;
            } else { respond(fd, "404 Not Found", "text/plain", "unknown action\n"); return; }
            respond(fd, "200 OK", "text/plain", "ok\n");
        } else if (path == "/" || path == "/index.html") {
            std::ifstream file((web_root_ + "/index.html").c_str(), std::ios::binary);
            if (!file) { respond(fd, "500 Internal Server Error", "text/plain", "index.html not found in web_root\n"); return; }
            std::ostringstream page;
            page << file.rdbuf();
            respond(fd, "200 OK", "text/html; charset=utf-8", page.str());
        } else {
            respond(fd, "404 Not Found", "text/plain", "not found\n");
        }
    }

    void serve()
    {
        while (serving_) {
            int fd = ::accept(listen_fd_, 0, 0);   // returns after the receive timeout at the latest
            if (fd < 0) continue;
            timeval tv = { 1, 0 };
            ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            handle(fd);
            ::close(fd);
        }
    }

    // ---------------------------------------------------------------- actions on the other components

    void toggle(const char* name)
    {
        RTT::TaskContext* peer = hasPeer(name) ? getPeer(name) : 0;
        if (!peer) return;
        if (peer->isRunning()) peer->stop(); else peer->start();
    }

public:
    WebMonitor(const std::string& name)
        : RTT::TaskContext(name, PreOperational),
          body_port_("body_state"), imu_a_port_("imu_a"), imu_b_port_("imu_b"), estimate_port_("estimate"),
          status_body_port_("status_body"), status_a_port_("status_imu_a"), status_b_port_("status_imu_b"),
          status_ahrs_port_("status_ahrs"), command_port_("rate_command"),
          bind_address_("127.0.0.1"), web_root_("."), port_(8765),
          cmd_x_(0), cmd_y_(0), cmd_z_(0), cmd_stamp_(0),
          do_level_(0), do_reset_(0), do_perturb_(0), do_toggle_a_(0), do_toggle_b_(0), do_gains_(0),
          new_kp_(-1), new_ki_(-1), serving_(false), listen_fd_(-1)
    {
        ports()->addPort(body_port_);
        ports()->addPort(imu_a_port_);
        ports()->addPort(imu_b_port_);
        ports()->addPort(estimate_port_);
        ports()->addPort(status_body_port_);
        ports()->addPort(status_a_port_);
        ports()->addPort(status_b_port_);
        ports()->addPort(status_ahrs_port_);
        ports()->addPort(command_port_).doc("Body rate asked for with the keyboard");
        addProperty("bind_address", bind_address_).doc("Address to listen on; 127.0.0.1 keeps the page local");
        addProperty("port", port_).doc("TCP port of the page");
        addProperty("web_root", web_root_).doc("Directory that holds index.html");
        // run.sh passes these two through the environment, so that the
        // deployment script does not depend on where the package is
        if (const char* root = std::getenv("IMU_AHRS_WEB_ROOT")) web_root_ = root;
        if (const char* port = std::getenv("IMU_AHRS_PORT")) port_ = std::atoi(port);
        std::memset(&snapshot_, 0, sizeof(snapshot_));
        snapshot_.body.attitude = snapshot_.estimate.attitude = identity();
        work_ = snapshot_;
    }

    bool configureHook()
    {
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd_ < 0) return false;
        int on = 1;
        ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
        timeval tv = { 0, 200000 };   // lets serve() notice a stop request
        ::setsockopt(listen_fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        sockaddr_in addr;
        std::memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port_);
        if (::inet_pton(AF_INET, bind_address_.c_str(), &addr.sin_addr) != 1 ||
            ::bind(listen_fd_, (sockaddr*)&addr, sizeof(addr)) != 0 || ::listen(listen_fd_, 16) != 0) {
            RTT::log(RTT::Error) << getName() << ": cannot listen on " << bind_address_ << ":" << port_
                                 << " (" << std::strerror(errno) << ")" << RTT::endlog();
            ::close(listen_fd_);
            listen_fd_ = -1;
            return false;
        }
        serving_ = true;
        server_ = std::thread(&WebMonitor::serve, this);
        RTT::log(RTT::Info) << getName() << ": page at http://" << bind_address_ << ":" << port_ << "/" << RTT::endlog();
        return true;
    }

    bool startHook()
    {
        stats_.start(this, getPeriod() > 0 ? 1.0 / getPeriod() : 0);
        return true;
    }

    void updateHook()
    {
        double t = now();

        // keyboard -> body. The body stops by itself when commands stop coming.
        if (t - cmd_stamp_ < 0.3) {
            RateCommand cmd;
            cmd.rate = vec(cmd_x_, cmd_y_, cmd_z_);
            command_port_.write(cmd);
        }

        RTT::TaskContext* ahrs = hasPeer("ahrs") ? getPeer("ahrs") : 0;
        RTT::TaskContext* body = hasPeer("body") ? getPeer("body") : 0;
        if (do_level_.exchange(0) && body) {
            RTT::OperationCaller<void()> level = body->getOperation("level");
            if (level.ready()) level();
        }
        if (do_reset_.exchange(0) && ahrs) {
            RTT::OperationCaller<void()> reset = ahrs->getOperation("reset");
            if (reset.ready()) reset();
        }
        if (do_perturb_.exchange(0) && ahrs) {
            RTT::OperationCaller<void(double)> perturb = ahrs->getOperation("perturb");
            if (perturb.ready()) perturb(40.0);
        }
        if (do_toggle_a_.exchange(0)) toggle("imu_a");
        if (do_toggle_b_.exchange(0)) toggle("imu_b");
        RTT::Property<double> kp, ki;
        if (ahrs) {
            kp = ahrs->properties()->getProperty("kp");
            ki = ahrs->properties()->getProperty("ki");
        }
        if (do_gains_.exchange(0) && kp.ready() && ki.ready()) {
            double p = new_kp_, i = new_ki_;
            if (p >= 0 && p <= 50) kp.set(p);
            if (i >= 0 && i <= 50) ki.set(i);
        }

        body_port_.read(work_.body);
        imu_a_port_.read(work_.imu_a);
        imu_b_port_.read(work_.imu_b);
        estimate_port_.read(work_.estimate);
        status_body_port_.read(work_.status_body);
        status_a_port_.read(work_.status_a);
        status_b_port_.read(work_.status_b);
        status_ahrs_port_.read(work_.status_ahrs);
        work_.a_running = hasPeer("imu_a") && getPeer("imu_a")->isRunning();
        work_.b_running = hasPeer("imu_b") && getPeer("imu_b")->isRunning();
        work_.kp = kp.ready() ? kp.get() : 0;
        work_.ki = ki.ready() ? ki.get() : 0;
        if (stats_.tick(t)) work_.status_monitor = stats_.status;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot_ = work_;
        }
    }

    void cleanupHook()
    {
        serving_ = false;
        if (server_.joinable()) server_.join();
        if (listen_fd_ >= 0) ::close(listen_fd_);
        listen_fd_ = -1;
    }

    ~WebMonitor()
    {
        serving_ = false;
        if (server_.joinable()) server_.join();
        if (listen_fd_ >= 0) ::close(listen_fd_);
    }
};

} // namespace imu_ahrs

ORO_LIST_COMPONENT_TYPE(imu_ahrs::WebMonitor)
ORO_CREATE_COMPONENT_LIBRARY()
