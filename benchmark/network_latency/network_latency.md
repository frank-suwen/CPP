# Network Latency Notes: UDP, epoll, Batching, and Tail Latency

## 1. Goal

This week focused on low-latency networking fundamentals:

- UDP vs TCP tradeoffs
- non-blocking sockets
- `epoll` event loops
- burst traffic simulation
- p50 / p99 latency measurement

The goal was to build a UDP echo system from scratch and observe how batching affects latency.

--- 

## 2. System Built

I implemented a UDP echo system with two components:

- `udp_echo_server.cpp`
- `udp_burst_client.cpp`

The server uses:

- IPv4 UDP socket
- non-blocking mode with `fcntl`
- `epoll`
- drain loop to process multiple datagrams per readiness event

The client sends fixed-size UDP messages with sequence numbers, records send timestamps, receives echo replies, and computes RTT latency percentiles.

---

## 3. UDP Echo Server Design

The server creates a UDP socket:

```cpp
socket(AF_INET, SOCK_DGRAM, 0)
```

The binds to port 9000.

Unlike TCP, UDP does not use `listen()` or `accept()`. Each datagram contains the sender address, so the server can reply using `sendto()`.

The server was upgraded to non-blocking mode:
```cpp
fcntl(fd, F_SETFL, flags | O_NONBLOCK)
```

Then registered with `epoll`:
```cpp
epoll_ctl(epfd, EPOLL_CTL_ADD, sockfd, &event)
```

The server waits for readability:
```cpp
epoll_wait(epfd, events, MAX_EVENTS, -1)
```

When the socket is readable, the server drains queued datagrams with `recvfrom()` until it gets `EAGAIN` or `EWOULDBLOCK`.

This drain loop is the basic batching pattern.

---

## Client Design

The client send fixed-size 64-byte message:
```cpp
struct Message {
    std::uint64_t seq;
    char padding[56];
}
```

Each message includes a sequence number so that returned echos can be matched with their send timestamp.

For each echo, the client computes approximate round-trip time:
```cpp
recv_time - send_times[seq]
```

The client reports:
- total sent
- received count
- loss count
- p50 RTT
- p99 RTT

---

## 5. Benchmark Results

All measurements were taken on localhost inside an Azure Linux VM.

**Burst Size** | **Sent** | **Received** | **Lost** | **p50 RTT** | **p99 RTT**
-------------- | -------- | ------------ | -------- | ----------- | -----------
1              | 100000   | 100000       | 0        | 11,900 ns   | 17,800 ns
32             | 100000   | 100000       | 0        | 185,200 ns  | 238,001 ns
128            | 100000   | 100000       | 0        | 720,002 ns  | 922,603 ns

## 6. Interpretation

The burst size had a major effect on latency.

With burst size 1, the client sends one packet and then receives its echo. This creates minimal queueing and produces the lowest p50 and p99 RTT.

With burst size 32 and 128, the client sends many packets before reciving responsoes. This creates queuing delay in the client, kernel socket buffers, server event loop, and receive path. 

As a result, both p50 and p99 latency increased as burst size increased. 

Thhis demonstrates an important low-latency systems trade-off:

- Batching can reduce per-event overhead, but larger batches can increase queuing delay and tail latency.

---

## 7. Sources of Latency

The measured RTT includes more than network transmission time.

It includes:
- client timestamp overhead
- `sendto()` syscall
- kernel UDP stack
- socket buffer queueing
- server `epoll_wait()`
- server `recvfrom()`
- server `sendto()`
- client `recvfrom()``
- OS scheduling
- VM overhead

Because this benchmark runs on localhost, it does not measure physical netowrk latency. It measures localhost UDP echo RTT.

---

## 8. UDP vs TCP Tradeoffs

**UDP**

Advantages:
- connectionless
- low overhead
- preserves message boundaries
- no connection setup
- common for market data distribution

Disadvantages:
- no delivery guarantee
- no ordering guarantee
- no built-in retransmission
- no built-in congestion control
- application must handle packet loss and sequencing

**TCP**

Advantages:
- reliable delivery
- ordered byte stream
- retransmission handled by transport layer
- congestion control built in

Disadvantages:
- connection setup overhead
- stream abstraction can require message framing
- head-of-line blocking
- retransmissions can increase tail latency
- less suitable when latest data is more important than old data

---

## 9. Relevance to HFT / Low-Latency Systems

UDP is often used for market data because the newest update may be more valuable than retransmitting stale data

In low-latency systems, engineers care about:
- p99 latency, not average latency
- queueing delay under burst traffic
- packet loss behavior
- syscall overhead
- kernel/network stack behavior
- batching tradeoffs

This lab demonstrated that even on localhost, burst size can significantly affect tail latency.

---

## 10. Final Takeaway

Networking performance is not only about protocol choice. It is also about traffic shape and queueing behavior. 

For low-latency systems:
- use UDP when message boundaries and low overhead matter
- expect and design for packet loss
- measture p50 and p99 latency
- be careful with batching because it can improve throughput but hurt tail latency
- always distinguish localhost RTT from real network latency