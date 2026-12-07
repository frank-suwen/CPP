#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

using Clock = std::chrono::steady_clock;

struct Message {
    std::uint64_t seq;
    char padding[56];
};

static_assert(sizeof(Message) == 64);

std::uint64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        Clock::now().time_since_epoch()
    ).count();
}

int main() {
    constexpr int PORT = 9000;
    constexpr std::size_t TOTAL_MESSAGES = 100'000;
    constexpr std::size_t BURST_SIZE = 128;

    int sockfd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0) {
        std::cerr << "socket failed: " << std::strerror(errno) << "\n";
        return 1;
    }

    timeval timeout{};
    timeout.tv_sec = 2;

    if (::setsockopt(sockfd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0) {
        std::cerr << "setsockopt failed: " << std::strerror(errno) << "\n";
        ::close(sockfd);
        return 1;
    }

    sockaddr_in server_addr{};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(PORT);

    if (::inet_pton(AF_INET, "127.0.0.1", &server_addr.sin_addr) != 1) {
        std::cerr << "inet_pton failed\n";
        ::close(sockfd);
        return 1;
    }

    std::vector<std::uint64_t> send_times(TOTAL_MESSAGES, 0);
    std::vector<std::uint64_t> latencies_ns;
    latencies_ns.reserve(TOTAL_MESSAGES);

    std::vector<std::uint8_t> seen(TOTAL_MESSAGES, 0);
    std::size_t duplicate_count = 0;

    Message msg{};
    Message recv_msg{};

    std::size_t sent_count = 0;

    auto benchmark_start = Clock::now();

    while (sent_count < TOTAL_MESSAGES) {
        std::size_t batch_end = std::min(sent_count + BURST_SIZE, TOTAL_MESSAGES);

        for (; sent_count < batch_end; ++sent_count) {
            msg.seq = sent_count;
            send_times[msg.seq] = now_ns();

            ssize_t sent = ::sendto(
                sockfd,
                &msg,
                sizeof(msg),
                0,
                reinterpret_cast<sockaddr*>(&server_addr),
                sizeof(server_addr)
            );

            if (sent < 0) {
                std::cerr << "sendto failed at seq " << msg.seq
                          << ": " << std::strerror(errno) << "\n";
            }
        }

        for (std::size_t i = 0; i < BURST_SIZE && latencies_ns.size() < sent_count; ++i) {
            ssize_t n = ::recvfrom(
                sockfd,
                &recv_msg,
                sizeof(recv_msg),
                0,
                nullptr,
                nullptr
            );

            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }

                std::cerr << "recvfrom failed: " << std::strerror(errno) << "\n";
                break;
            }

            if (n == static_cast<ssize_t>(sizeof(Message)) &&
                recv_msg.seq < TOTAL_MESSAGES &&
                send_times[recv_msg.seq] != 0) {
                
                std::uint64_t recv_time = now_ns();
                std::size_t seq = static_cast<std::size_t>(recv_msg.seq);

                if (seen[seq] == 0) {
                    seen[seq] = 1;

                    latencies_ns.push_back(recv_time - send_times[seq]);
                } else {
                    ++duplicate_count;
                }
            }
        }
    }

    while (latencies_ns.size() < TOTAL_MESSAGES) {
        ssize_t n = ::recvfrom(
            sockfd,
            &recv_msg,
            sizeof(recv_msg),
            0,
            nullptr,
            nullptr
        );

        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }

            std::cerr << "recvfrom failed during drain: " << std::strerror(errno) << "\n";
            break;
        }

        if (n == static_cast<ssize_t>(sizeof(Message)) &&
            recv_msg.seq < TOTAL_MESSAGES &&
            send_times[recv_msg.seq] != 0) {

            std::uint64_t recv_time = now_ns();
            std::size_t seq = static_cast<std::size_t>(recv_msg.seq);

            if (seen[seq] == 0) {
                seen[seq] = 1;

                latencies_ns.push_back(recv_time - send_times[seq]);
            } else {
                ++duplicate_count;
            }
        }
    }

    auto benchmark_end = Clock::now();

    double elapsed_seconds = std::chrono::duration<double>(benchmark_end - benchmark_start).count();

    std::sort(latencies_ns.begin(), latencies_ns.end());

    std::size_t received = latencies_ns.size();
    std::size_t lost = TOTAL_MESSAGES - received;

    auto percentile = [&](double p) -> std::uint64_t {
        if (latencies_ns.empty()) {
            return 0;
        }

        std::size_t idx = static_cast<std::size_t>(
            p * (latencies_ns.size() - 1)
        );
        
        return latencies_ns[idx];
    };

    double echo_rate = static_cast<double>(latencies_ns.size()) / elapsed_seconds;

    std::cout << "Total attempted: " << TOTAL_MESSAGES << "\n";
    std::cout << "Unique echos:    " << received << "\n";
    std::cout << "Missing echos:   " << lost << "\n";
    std::cout << "Duplicates:      " << duplicate_count << "\n";
    std::cout << "p50 RTT:         " << percentile(0.50) << " ns\n";
    std::cout << "p99 RTT:         " << percentile(0.99) << " ns\n";
    std::cout << "Elapsed:         " << elapsed_seconds << " s\n";
    std::cout << "Echo rate:       " << echo_rate << " samples/s\n";

    ::close(sockfd);
    return 0;
}