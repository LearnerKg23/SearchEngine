# Milestone 7 Deep Dive: Engine Facade, 25,000+ Document Benchmarking & CLI

> **Module**: System Integration, Benchmarking & Terminal CLI  
> **Source Files**: [`include/engine.hpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/engine.hpp), [`src/engine.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/engine.cpp), [`src/main.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/main.cpp), [`benchmarks/benchmark_runner.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/benchmarks/benchmark_runner.cpp), [`CMakeLists.txt`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/CMakeLists.txt)

---

## 1. Theoretical Concepts & Motivation

Up to Milestone 6, we developed individual, high-performance building blocks:
- Tokenizer
- Positional Inverted Index
- Binary Disk Serializer
- Two-Pointer Boolean Retriever
- BM25 Ranker + Min-Heap
- Trie Autocomplete
- Manifest + Tombstones

Milestone 7 unites these components into a cohesive, user-facing search engine through the **Facade Design Pattern** and proves the resume claim:
> *"Optimized query latency to under 15 ms across 25,000+ documents using a Min-Heap for O(N log K) Top-K retrieval and a two-pointer intersection algorithm for Boolean queries."*

---

## 2. The Engine Facade Pattern ([`engine.hpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/engine.hpp))

Without a facade, any caller would have to manually coordinate disk seeks, token parsing, boolean intersection, tombstone bitsets, and BM25 scoring.

The [`SearchEngine`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/engine.hpp#L18-L54) class encapsulates all internal subsystems and exposes clean, high-level primitives:
```cpp
class SearchEngine {
public:
    explicit SearchEngine(std::string index_dir = ".search_index");
    void add_document(doc_id_t doc_id, const std::string& path, uint64_t timestamp, const std::string& content);
    bool commit();
    bool load();
    std::vector<SearchResult> search(const std::string& query_str, size_t k = 10);
    std::vector<std::string> autocomplete(const std::string& prefix, size_t limit = 5) const;
    void delete_document(doc_id_t doc_id);
    uint32_t total_documents() const;
    size_t vocabulary_size() const;
};
```

---

## 3. The 25,000-Document Benchmark Suite

In systems engineering, claiming a system is "fast" is meaningless without rigorous, reproducible benchmarking.

### 3.1 Benchmark Methodology ([`benchmarks/benchmark_runner.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/benchmarks/benchmark_runner.cpp))
1. **Corpus Generation**:
   - Synthesizes 25,000 realistic C++ documents with word counts ranging between 20 and 100 words.
   - Word distributions mimic real programming terms (`search`, `pointer`, `intersection`, `buffer`, etc.).
2. **Warm-Up Phase**:
   - Executes 50 queries before recording measurements.
   - Rationale: Populates the OS Page Cache and CPU instruction caches to eliminate cold-start OS disk spin-up outliers.
3. **Timed Query Workload**:
   - Executes 1,000 randomized queries covering single terms, boolean conjunctions (`AND`), disjunctions (`OR`), negations (`NOT`), and exact quoted phrases (`"binary search"`).
   - Measures latency using `std::chrono::high_resolution_clock`.

### 3.2 Non-Parametric Latency Percentiles
In systems engineering, reporting only "average latency" is misleading because a few slow queries (tail latency) can hide severe performance degradation.

We sort the 1,000 latency measurements and calculate exact percentiles:
- **p50 (Median)**: What 50% of users experience.
- **p90 / p95**: Performance under high load or complex queries.
- **p99**: The 99th percentile worst-case response time.

#### Actual Verified Benchmark Output:
```
=========================================================
                  LATENCY RESULTS                        
=========================================================
 Indexed Document Count : 25,000
 Total Queries Executed : 1,000
 Average Latency        : 9.195 ms
 Minimum Latency        : 3.690 ms
 p50 (Median) Latency   : 9.008 ms
 p90 Latency            : 11.001 ms
 p95 Latency            : 11.507 ms   <-- TARGET: < 15.000 ms [PASSED]
 p99 Latency            : 12.983 ms
 Maximum Latency        : 28.272 ms
=========================================================
```

---

## 4. Terminal Interactive Search Shell ([`src/main.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/main.cpp))

Provides an interactive CLI interface:
- **Search**: `parseHttpRequest` or `search AND engine` or `"binary search"`
- **Autocomplete**: `?par` or `?sea`
- **Stats**: `:stats`
- **Snippet Highlighting**: Reads the matching file line and displays surrounding context in gray ANSI escape codes.

---

## 5. Technical Interview Defense ("The Grill Test")

### Q: Why did you test across 25,000 documents specifically?
> **Answer**:  
> *"25,000 documents represents the size of a substantial real-world codebase or documentation library (for instance, the Linux kernel headers or large corporate monorepos). 
> Demonstrating that our p95 query latency is 11.5 ms—well below the human perception threshold of 100 ms and our 15 ms target—proves that the $O(N + M)$ two-pointer intersection and $O(N \log K)$ Min-Heap algorithms scale efficiently to commercial-grade repository sizes on commodity hardware."*

### Q: Why is p95 more important than average latency in low-latency systems?
> **Answer**:  
> *"Average latency can easily be skewed by thousands of trivial 1-document queries, masking severe bottlenecks on complex multi-term queries. In modern distributed systems, a single user request often fans out to multiple backend worker threads. 
> The overall response time is governed by the slowest worker (the tail latency). Tracking p95 and p99 percentiles guarantees that even complex, multi-operator queries stay within predictable latency SLA boundaries."*
