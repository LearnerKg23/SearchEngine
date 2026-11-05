# Milestone 8 Deep Dive: Embedded C++ HTTP Server, REST API & Container Deployment

> **Module**: Network Server, REST API & Cloud Containerization  
> **Source Files**: [`src/server.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/server.cpp), [`web/index.html`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/web/index.html), [`Dockerfile`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/Dockerfile), [`render.yaml`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/render.yaml)

---

## 1. Theoretical Concepts & Motivation

A local search engine that only runs in a terminal cannot easily be showcased to recruiters, peers, or non-technical stakeholders.

To bridge this gap without bloating the codebase with heavy third-party web frameworks (such as Boost.Beast, Oat++, or Crow), we built an **embedded, zero-dependency C++ HTTP web server** using raw low-level sockets.

---

## 2. Low-Level Berkeley Socket Network Programming

In [`src/server.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/server.cpp), the server is cross-platform across Linux and Windows:
- **POSIX Sockets** on Linux: `<sys/socket.h>`, `<netinet/in.h>`, `<unistd.h>`.
- **Winsock2** on Windows: `<winsock2.h>`, `<ws2tcpip.h>`, linking `-lws2_32`.

### 2.1 The TCP Server Lifecycle
```
1. socket(AF_INET, SOCK_STREAM, 0)       --> Create TCP IPv4 endpoint
2. setsockopt(SOL_SOCKET, SO_REUSEADDR)  --> Allow instant port binding on restart
3. bind(server_sock, &server_addr)       --> Bind to port 8080 (or $PORT)
4. listen(server_sock, 128)              --> Set backlog queue size
5. accept(server_sock, &client_addr)     --> Blocking call waiting for incoming browser connection
6. recv() / send()                       --> Read HTTP request and transmit HTTP response
7. close() / closesocket()               --> Terminate connection
```

---

## 3. Custom HTTP/1.1 Protocol & REST API Engine

### 3.1 Custom URL Decoder ([`src/server.cpp#L32-L52`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/server.cpp#L32-L52))
Browsers send special characters as percent-encoded sequences (e.g. `%20` for space, `%22` for quotes):
```cpp
std::string url_decode(const std::string& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            int val = 0;
            std::istringstream is(in.substr(i + 1, 2));
            if (is >> std::hex >> val) {
                out += static_cast<char>(val);
                i += 2;
            }
        } else if (in[i] == '+') {
            out += ' ';
        } else {
            out += in[i];
        }
    }
    return out;
}
```

### 3.2 Endpoints Supported:
1. `GET /` or `GET /index.html`: Serves the modern HTML5/CSS3 Web UI.
2. `GET /api/autocomplete?prefix=par`: Returns real-time Trie suggestions in JSON format.
3. `GET /api/search?q=parseHttpRequest&k=10`: Runs BM25 ranking and returns results with latency in milliseconds.

---

## 4. Multi-Stage Production Docker Architecture

In [`Dockerfile`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/Dockerfile):

```dockerfile
# Stage 1: Build Environment
FROM gcc:12-bookworm AS builder
WORKDIR /app
COPY include/ ./include/
COPY src/ ./src/
COPY web/ ./web/
COPY CMakeLists.txt ./
RUN g++ -std=c++17 -O3 -Iinclude src/*.cpp -lpthread -o /app/server

# Stage 2: Minimal Runtime Environment
FROM debian:bookworm-slim
WORKDIR /app
COPY --from=builder /app/server /app/server
COPY web/ /app/web/
ENV PORT=8080
EXPOSE 8080
CMD ["/app/server"]
```

### Why Multi-Stage Builds Matter:
- A build container containing compilers (`g++`), headers, and tools is typically **> 1.2 GB**.
- By copying **only the compiled static binary** into `debian:bookworm-slim`, the final production image is only **~80 MB**.
- This enables near-instant container deployments and minimizes security attack surfaces.

---

## 5. Technical Interview Defense ("The Grill Test")

### Q: Why build an HTTP server using raw sockets instead of using an established library like Boost.Beast or Crow?
> **Answer**:  
> *"Using an external HTTP framework would have introduced hundreds of thousands of lines of external dependencies and complicated build configurations for what is fundamentally a lightweight API. 
> Writing a raw Berkeley socket HTTP/1.1 server from scratch demonstrates an end-to-end understanding of TCP/IP handshakes, socket options (`SO_REUSEADDR`), stream buffering, URL decoding, and HTTP response framing. It keeps the binary lightweight (< 5 MB) and completely self-contained with zero third-party dependencies."*

### Q: How does the server handle concurrent requests?
> **Answer**:  
> *"On POSIX platforms (Linux/Docker), the main thread accepts incoming TCP client connections and immediately dispatches each socket to a detached `std::thread` executing `handle_client`. 
> Because our `IndexReader` and `BM25Ranker` components are thread-safe for concurrent read queries (reading from separate file descriptors or synchronized memory streams), multiple users can query the search engine simultaneously without blocking."*
