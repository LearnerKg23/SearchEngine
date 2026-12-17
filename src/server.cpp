#include "engine.hpp"
#include <iostream>
#include <string>
#include <vector>
#include <sstream>
#include <chrono>
#ifndef _WIN32
  #include <thread>
#endif
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <unordered_map>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #ifdef _MSC_VER
    #pragma comment(lib, "ws2_32.lib")
  #endif
  using socket_t = SOCKET;
  #define CLOSE_SOCKET(s) closesocket(s)
#else
  #include <mutex>
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <unistd.h>
  using socket_t = int;
  #define CLOSE_SOCKET(s) close(s)
  constexpr socket_t INVALID_SOCKET = -1;
  constexpr int SOCKET_ERROR = -1;
  static std::mutex g_engine_mutex;
#endif

// Decodes percent-encoded URL parameters (e.g. %20 -> space, %22 -> ")
std::string url_decode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            int val = 0;
            std::istringstream is(in.substr(i + 1, 2));
            if (is >> std::hex >> val) {
                out += static_cast<char>(val);
                i += 2;
            } else {
                out += in[i];
            }
        } else if (in[i] == '+') {
            out += ' ';
        } else {
            out += in[i];
        }
    }
    return out;
}

// Escapes JSON string characters
std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 10);
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 32) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

std::string get_query_param(const std::string& params, const std::string& key) {
    std::string needle = key + "=";
    size_t pos = 0;
    while (pos < params.size()) {
        if (params.compare(pos, needle.size(), needle) == 0 && (pos == 0 || params[pos - 1] == '&')) {
            size_t val_start = pos + needle.size();
            size_t val_end = params.find('&', val_start);
            return url_decode(params.substr(val_start, val_end == std::string::npos ? std::string::npos : val_end - val_start));
        }
        size_t next_amp = params.find('&', pos);
        if (next_amp == std::string::npos) break;
        pos = next_amp + 1;
    }
    return "";
}

std::string extract_json_string(const std::string& body, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    size_t kpos = body.find(pat);
    if (kpos == std::string::npos) return "";
    size_t colon = body.find(':', kpos + pat.size());
    if (colon == std::string::npos) return "";
    size_t q1 = body.find('"', colon + 1);
    if (q1 == std::string::npos) return "";
    std::string out;
    for (size_t i = q1 + 1; i < body.size(); ++i) {
        if (body[i] == '\\' && i + 1 < body.size()) {
            char nxt = body[++i];
            if (nxt == 'n') out += '\n';
            else if (nxt == 'r') out += '\r';
            else if (nxt == 't') out += '\t';
            else out += nxt;
        } else if (body[i] == '"') {
            return out;
        } else {
            out += body[i];
        }
    }
    return out;
}

void send_response(socket_t client_sock, const std::string& status, const std::string& content_type, const std::string& body) {
    std::string header = "HTTP/1.1 " + status + "\r\n"
                         "Content-Type: " + content_type + "\r\n"
                         "Cache-Control: no-store, no-cache, must-revalidate\r\n"
                         "Access-Control-Allow-Origin: *\r\n"
                         "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
                         "Access-Control-Allow-Headers: Content-Type\r\n"
                         "Connection: close\r\n"
                         "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
    send(client_sock, header.data(), static_cast<int>(header.size()), 0);
    if (!body.empty()) {
        send(client_sock, body.data(), static_cast<int>(body.size()), 0);
    }
}

void handle_client(socket_t client_sock, SearchEngine* engine, const std::string& web_root) {
    std::string raw_request;
    char buffer[4096];
    size_t header_end = std::string::npos;
    size_t content_length = 0;

    while (raw_request.size() < 262144) {
        int bytes_received = recv(client_sock, buffer, sizeof(buffer), 0);
        if (bytes_received <= 0) break;
        raw_request.append(buffer, bytes_received);

        if (header_end == std::string::npos) {
            header_end = raw_request.find("\r\n\r\n");
            if (header_end != std::string::npos) {
                std::string headers_part = raw_request.substr(0, header_end);
                std::string lower_headers = headers_part;
                for (char& c : lower_headers) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                size_t cl_pos = lower_headers.find("content-length:");
                if (cl_pos != std::string::npos) {
                    content_length = static_cast<size_t>(std::strtoul(lower_headers.c_str() + cl_pos + 15, nullptr, 10));
                }
            }
        }

        if (header_end != std::string::npos) {
            size_t total_expected = header_end + 4 + content_length;
            if (raw_request.size() >= total_expected) break;
        }
    }

    if (raw_request.empty()) {
        CLOSE_SOCKET(client_sock);
        return;
    }

    std::string req_body;
    if (header_end != std::string::npos && raw_request.size() > header_end + 4) {
        req_body = raw_request.substr(header_end + 4, content_length);
    }

    std::istringstream req_stream(raw_request);
    std::string method, full_path, protocol;
    req_stream >> method >> full_path >> protocol;

    if (method == "OPTIONS") {
        send_response(client_sock, "204 No Content", "text/plain", "");
        CLOSE_SOCKET(client_sock);
        return;
    }

    if (method != "GET" && method != "POST") {
        send_response(client_sock, "405 Method Not Allowed", "text/plain", "");
        CLOSE_SOCKET(client_sock);
        return;
    }

    std::string path = full_path;
    std::string query_params;
    size_t q_pos = full_path.find('?');
    if (q_pos != std::string::npos) {
        path = full_path.substr(0, q_pos);
        query_params = full_path.substr(q_pos + 1);
    }

    // Route 1: Serve UI (GET / or /index.html)
    if (method == "GET" && (path == "/" || path == "/index.html")) {
        std::string html_path = web_root + "/index.html";
        std::ifstream file(html_path, std::ios::binary);
        if (!file.is_open()) {
            send_response(client_sock, "404 Not Found", "text/plain", "File Not Found");
            CLOSE_SOCKET(client_sock);
            return;
        }

        std::string content((std::istreambuf_iterator<char>(file)),
                            std::istreambuf_iterator<char>());
        send_response(client_sock, "200 OK", "text/html; charset=utf-8", content);
        CLOSE_SOCKET(client_sock);
        return;
    }

    // Route 2: Autocomplete API (GET /api/autocomplete?prefix=...&limit=...)
    if (method == "GET" && path == "/api/autocomplete") {
        std::string prefix = get_query_param(query_params, "prefix");
        std::string limit_str = get_query_param(query_params, "limit");
        size_t limit = 5;
        if (!limit_str.empty()) {
            int parsed = std::atoi(limit_str.c_str());
            if (parsed >= 1 && parsed <= 20) limit = static_cast<size_t>(parsed);
        }

#ifndef _WIN32
        std::lock_guard<std::mutex> lock(g_engine_mutex);
#endif
        auto suggestions = engine->autocomplete(prefix, limit);

        std::string json = "{\"prefix\":\"" + json_escape(prefix) + "\",\"suggestions\":[";
        for (size_t i = 0; i < suggestions.size(); ++i) {
            json += "\"" + json_escape(suggestions[i]) + "\"";
            if (i + 1 < suggestions.size()) json += ",";
        }
        json += "]}";

        send_response(client_sock, "200 OK", "application/json; charset=utf-8", json);
        CLOSE_SOCKET(client_sock);
        return;
    }

    // Route 3: Search API (GET /api/search?q=...&k=...)
    if (method == "GET" && path == "/api/search") {
        std::string query_str = get_query_param(query_params, "q");
        std::string k_str = get_query_param(query_params, "k");
        size_t k = 10;
        if (!k_str.empty()) {
            int parsed = std::atoi(k_str.c_str());
            if (parsed >= 1 && parsed <= 50) k = static_cast<size_t>(parsed);
        }

#ifndef _WIN32
        std::lock_guard<std::mutex> lock(g_engine_mutex);
#endif
        auto t0 = std::chrono::high_resolution_clock::now();
        auto results = engine->search(query_str, k);
        auto t1 = std::chrono::high_resolution_clock::now();
        std::chrono::duration<double, std::milli> duration = t1 - t0;

        std::string json = "{";
        json += "\"query\":\"" + json_escape(query_str) + "\",";
        json += "\"k\":" + std::to_string(k) + ",";
        json += "\"latency_ms\":" + std::to_string(duration.count()) + ",";
        json += "\"total_hits\":" + std::to_string(results.size()) + ",";
        json += "\"results\":[";
        for (size_t i = 0; i < results.size(); ++i) {
            const auto& r = results[i];
            json += "{";
            json += "\"doc_id\":" + std::to_string(r.doc_id) + ",";
            json += "\"path\":\"" + json_escape(r.path) + "\",";
            json += "\"score\":" + std::to_string(r.score) + ",";
            json += "\"is_definition\":" + std::string(r.is_definition ? "true" : "false") + ",";
            json += "\"snippet\":\"" + json_escape(r.snippet) + "\"";
            json += "}";
            if (i + 1 < results.size()) json += ",";
        }
        json += "]}";

        send_response(client_sock, "200 OK", "application/json; charset=utf-8", json);
        CLOSE_SOCKET(client_sock);
        return;
    }

    // Route 4: Index Stats & Corpus Explorer (GET /api/stats)
    if (method == "GET" && path == "/api/stats") {
#ifndef _WIN32
        std::lock_guard<std::mutex> lock(g_engine_mutex);
#endif
        auto docs = engine->list_documents();
        std::unordered_map<std::string, size_t> ext_counts;
        for (const auto& d : docs) {
            size_t dot = d.path.find_last_of('.');
            std::string ext = (dot != std::string::npos) ? d.path.substr(dot) : "other";
            ext_counts[ext]++;
        }

        std::string json = "{";
        json += "\"total_documents\":" + std::to_string(engine->total_documents()) + ",";
        json += "\"deleted_documents\":" + std::to_string(engine->deleted_documents()) + ",";
        json += "\"vocabulary_size\":" + std::to_string(engine->vocabulary_size()) + ",";
        json += "\"avg_doc_length\":" + std::to_string(engine->average_doc_length()) + ",";
        json += "\"file_types\":{";
        size_t ec = 0;
        for (const auto& kv : ext_counts) {
            if (ec++ > 0) json += ",";
            json += "\"" + json_escape(kv.first) + "\":" + std::to_string(kv.second);
        }
        json += "},\"documents\":[";
        for (size_t i = 0; i < docs.size(); ++i) {
            if (i > 0) json += ",";
            json += "{\"doc_id\":" + std::to_string(docs[i].id)
                 + ",\"path\":\"" + json_escape(docs[i].path)
                 + "\",\"length\":" + std::to_string(docs[i].length)
                 + ",\"timestamp\":" + std::to_string(docs[i].timestamp) + "}";
        }
        json += "]}";

        send_response(client_sock, "200 OK", "application/json; charset=utf-8", json);
        CLOSE_SOCKET(client_sock);
        return;
    }

    // Route 5: Live Document Ingestion (POST /api/documents)
    if (method == "POST" && path == "/api/documents") {
        std::string doc_path = extract_json_string(req_body, "path");
        std::string content = extract_json_string(req_body, "content");
        if (doc_path.empty()) doc_path = get_query_param(req_body, "path");
        if (content.empty()) content = get_query_param(req_body, "content");

        if (doc_path.empty() || content.empty()) {
            send_response(client_sock, "400 Bad Request", "application/json", "{\"error\":\"Both path and content are required\"}");
            CLOSE_SOCKET(client_sock);
            return;
        }

#ifndef _WIN32
        std::lock_guard<std::mutex> lock(g_engine_mutex);
#endif
        doc_id_t new_id = engine->next_doc_id();
        uint64_t ts = static_cast<uint64_t>(std::time(nullptr));
        engine->add_document(new_id, doc_path, ts, content);
        engine->commit();

        std::string json = "{\"ok\":true,\"doc_id\":" + std::to_string(new_id)
                         + ",\"path\":\"" + json_escape(doc_path)
                         + "\",\"total_documents\":" + std::to_string(engine->total_documents()) + "}";
        send_response(client_sock, "200 OK", "application/json; charset=utf-8", json);
        CLOSE_SOCKET(client_sock);
        return;
    }

    // Route 6: Soft-Delete Document via Tombstone (POST /api/delete?doc_id=...)
    if (method == "POST" && path == "/api/delete") {
        std::string id_str = get_query_param(query_params, "doc_id");
        if (id_str.empty()) id_str = get_query_param(req_body, "doc_id");
        if (id_str.empty()) {
            send_response(client_sock, "400 Bad Request", "application/json", "{\"error\":\"doc_id required\"}");
            CLOSE_SOCKET(client_sock);
            return;
        }
        doc_id_t id = static_cast<doc_id_t>(std::strtoul(id_str.c_str(), nullptr, 10));
#ifndef _WIN32
        std::lock_guard<std::mutex> lock(g_engine_mutex);
#endif
        engine->delete_document(id);
        std::string json = "{\"ok\":true,\"doc_id\":" + std::to_string(id)
                         + ",\"total_documents\":" + std::to_string(engine->total_documents())
                         + ",\"deleted_documents\":" + std::to_string(engine->deleted_documents()) + "}";
        send_response(client_sock, "200 OK", "application/json; charset=utf-8", json);
        CLOSE_SOCKET(client_sock);
        return;
    }

    // Default 404
    send_response(client_sock, "404 Not Found", "text/plain", "");
    CLOSE_SOCKET(client_sock);
}

int main(int argc, char* argv[]) {
    int port = 8080;
    const char* env_port = std::getenv("PORT");
    if (env_port) {
        port = std::atoi(env_port);
    } else if (argc >= 2) {
        port = std::atoi(argv[1]);
    }

    std::string index_dir = ".search_index";
    std::string web_root = "web";

#ifdef _WIN32
    WSADATA wsa_data;
    if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) {
        std::cerr << "WSAStartup failed\n";
        return 1;
    }
#endif

    std::cout << "[*] Initializing C++ Search Engine...\n";
    SearchEngine engine(index_dir);
    if (!engine.load() || engine.total_documents() < 10) {
        std::cout << "[*] Building initial index with repository source code & algorithms...\n";
        
        std::vector<std::string> files_to_index = {
            "include/common/types.hpp",
            "include/tokenizer/tokenizer.hpp",
            "src/tokenizer.cpp",
            "include/index/posting_list.hpp",
            "include/index/index_writer.hpp",
            "src/index_writer.cpp",
            "include/index/index_reader.hpp",
            "src/index_reader.cpp",
            "include/query/boolean_retriever.hpp",
            "src/boolean_retriever.cpp",
            "include/query/phrase_matcher.hpp",
            "src/phrase_matcher.cpp",
            "include/query/query_parser.hpp",
            "src/query_parser.cpp",
            "include/query/bm25_ranker.hpp",
            "src/bm25_ranker.cpp",
            "include/autocomplete/trie.hpp",
            "src/trie.cpp",
            "include/index/manifest.hpp",
            "src/manifest.cpp",
            "include/engine.hpp",
            "src/engine.cpp",
            "src/main.cpp",
            "src/server.cpp",
            "milestones/00_MASTER_ROADMAP.md",
            "milestones/milestone_1_tokenization_and_core_types.md",
            "milestones/milestone_2_positional_inverted_index_and_storage.md",
            "milestones/milestone_3_boolean_retrieval_and_phrase_search.md",
            "milestones/milestone_4_bm25_ranking_and_min_heap_top_k.md",
            "milestones/milestone_5_trie_autocomplete.md",
            "milestones/milestone_6_incremental_indexing_and_tombstones.md",
            "milestones/milestone_7_benchmarks_and_cli.md",
            "README.md"
        };

        doc_id_t doc_id = 0;
        for (const auto& path : files_to_index) {
            std::ifstream file(path);
            if (file.is_open()) {
                std::string content((std::istreambuf_iterator<char>(file)),
                                    std::istreambuf_iterator<char>());
                doc_id_t current_id = doc_id++;
                engine.add_document(current_id, path, 1700000000 + current_id, content);
            }
        }

        // Also index standard algorithmic modules
        {
            doc_id_t id1 = doc_id++;
            engine.add_document(id1, "algorithms/binary_search.cpp", 1700000050,
                "template<typename T> int binary_search(const std::vector<T>& arr, T target) { int low = 0, high = arr.size() - 1; while (low <= high) { int mid = low + (high - low) / 2; if (arr[mid] == target) return mid; } return -1; }");
            doc_id_t id2 = doc_id++;
            engine.add_document(id2, "algorithms/min_heap_top_k.cpp", 1700000051,
                "std::priority_queue<ScoredDoc, std::vector<ScoredDoc>, std::greater<ScoredDoc>> min_heap; // O(N log K) bounded Top-K retrieval for BM25 ranking");
            doc_id_t id3 = doc_id++;
            engine.add_document(id3, "networking/http_parser.cpp", 1700000052,
                "void parseHttpRequest(const std::string& buffer) { std::istringstream stream(buffer); std::string method, path; stream >> method >> path; } // Fast HTTP socket handler");
        }

        engine.commit();
    }
    std::cout << "[+] Search Engine ready (" << engine.total_documents() << " docs loaded).\n";

    socket_t server_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (server_sock == INVALID_SOCKET) {
        std::cerr << "Socket creation failed\n";
        return 1;
    }

    int opt = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    sockaddr_in server_addr{};
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(port);

    if (bind(server_sock, reinterpret_cast<sockaddr*>(&server_addr), sizeof(server_addr)) == SOCKET_ERROR) {
        std::cerr << "Bind failed on port " << port << "\n";
        CLOSE_SOCKET(server_sock);
        return 1;
    }

    if (listen(server_sock, 128) == SOCKET_ERROR) {
        std::cerr << "Listen failed\n";
        CLOSE_SOCKET(server_sock);
        return 1;
    }

    std::cout << "\n=========================================================\n";
    std::cout << "  C++ SEARCH ENGINE HTTP REST API & WEB SERVER ONLINE    \n";
    std::cout << "=========================================================\n";
    std::cout << "  Local URL   : http://localhost:" << port << "\n";
    std::cout << "  Search API  : http://localhost:" << port << "/api/search?q=parse\n";
    std::cout << "  Trie API    : http://localhost:" << port << "/api/autocomplete?prefix=par\n";
    std::cout << "=========================================================\n\n";

    while (true) {
        sockaddr_in client_addr{};
        int addr_len = sizeof(client_addr);
#ifdef _WIN32
        socket_t client_sock = accept(server_sock, reinterpret_cast<sockaddr*>(&client_addr), &addr_len);
#else
        socket_t client_sock = accept(server_sock, reinterpret_cast<sockaddr*>(&client_addr), reinterpret_cast<socklen_t*>(&addr_len));
#endif
        if (client_sock == INVALID_SOCKET) {
            continue;
        }

#ifdef _WIN32
        handle_client(client_sock, &engine, web_root);
#else
        std::thread(handle_client, client_sock, &engine, web_root).detach();
#endif
    }

    CLOSE_SOCKET(server_sock);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
