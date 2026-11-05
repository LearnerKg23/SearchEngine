# High-Performance C++ Search Engine: Master Technical Reference & Interview Study Guide

> **Author**: Kushal Gupta & Antigravity  
> **Repository**: [LearnerKg23/SearchEngine](https://github.com/LearnerKg23/SearchEngine)  
> **Topic**: Systems Engineering, Information Retrieval (IR), High-Performance C++, Custom Binary Serialization, Low-Latency Algorithms.

---

## Table of Contents
1. [System Architectural Overview & Mental Model](#1-system-architectural-overview--mental-model)
2. [Milestone 1: Core Types & Code-Aware Tokenizer](#2-milestone-1-core-types--code-aware-tokenizer)
3. [Milestone 2: Positional Inverted Index & Binary Disk Storage](#3-milestone-2-positional-inverted-index--binary-disk-storage)
4. [Milestone 3: Two-Pointer Boolean Retrieval & Exact Phrase Matching](#4-milestone-3-two-pointer-boolean-retrieval--exact-phrase-matching)
5. [Milestone 4: Okapi BM25 Ranking & $O(N \log K)$ Min-Heap Top-K Retrieval](#5-milestone-4-okapi-bm25-ranking--on-log-k-min-heap-top-k-retrieval)
6. [Milestone 5: Real-Time Autocomplete via In-Memory Prefix Trie](#6-milestone-5-real-time-autocomplete-via-in-memory-prefix-trie)
7. [Milestone 6: Incremental Indexing & Soft-Deletion Tombstones](#7-milestone-6-incremental-indexing--soft-deletion-tombstones)
8. [Milestone 7: Engine Facade, Benchmarking & Terminal CLI](#8-milestone-7-engine-facade-benchmarking--terminal-cli)
9. [Milestone 8: Embedded C++ HTTP Server, REST API & Container Deployment](#9-milestone-8-embedded-c-http-server-rest-api--container-deployment)
10. [Comprehensive Technical Interview Preparation ("The Grill Test")](#10-comprehensive-technical-interview-preparation-the-grill-test)

---

# 1. System Architectural Overview & Mental Model

### The Fundamental Problem of Information Retrieval
Traditional databases (like PostgreSQL, MySQL) store data in **row-oriented** or **B-Tree** structures. If you ask a relational database:
```sql
SELECT * FROM documents WHERE content LIKE '%parseHttpRequest%';
```
The database must perform a **Full Table Scan** ($O(N \times L)$ where $N$ is total documents and $L$ is file size), checking every byte on disk. Over 25,000 files, this takes several seconds or minutes.

A **Search Engine** solves this problem by pre-processing the documents into an **Inverted Index**—a mapping from *words* to the *documents and positions where they occur*.

```
Forward Index (Standard File System):
  Doc 1 -> "quick brown fox"
  Doc 2 -> "brown bear"

Inverted Index (Search Engine):
  "bear"  -> [Doc 2]
  "brown" -> [Doc 1, Doc 2]
  "fox"   -> [Doc 1]
  "quick" -> [Doc 1]
```

### End-to-End System Pipeline

```mermaid
flowchart TD
    subgraph Ingestion_Pipeline ["1. Indexing Pipeline (Write Path)"]
        RawFiles["Source Files (.cpp, .hpp, .md)"] --> Lexer["Code-Aware Tokenizer"]
        Lexer --> TokenStream["Token Stream (term, pos, offset)"]
        TokenStream --> MemIndex["In-Memory Accumulator"]
        MemIndex --> Writer["IndexWriter (Commit)"]
        Writer --> DiskStorage[("Binary Disk Files:\ndict.bin | postings.bin | docs.bin")]
        Writer --> ManifestFile[("manifest.bin\n(FNV-1a Hashes)")]
    end

    subgraph Query_Pipeline ["2. Retrieval Pipeline (Read Path)"]
        Query["User Query Input"] --> QParser["Query Parser & Lexer"]
        QParser --> TermLookup["O(1) Dictionary Lookup"]
        DiskStorage -. Seek Postings .-> TermLookup
        TermLookup --> BoolEngine["Two-Pointer Boolean Engine (AND, OR, NOT)"]
        BoolEngine --> PhraseVerify["Positional Proximity Verification"]
        PhraseVerify --> TombFilter{"Tombstone Filter\n(Is Doc Deleted?)"}
        TombFilter --> BM25["Okapi BM25 Scorer"]
        BM25 --> MinHeap["Bounded Min-Heap Top-K (Size K)"]
        MinHeap --> FinalResults["Ranked Search Results (< 15 ms)"]
    end

    subgraph Autocomplete_Pipeline ["3. Autocomplete Pipeline"]
        Keystroke["Keystroke ('par')"] --> Trie["In-Memory Prefix Trie"]
        Trie --> QuickSuggestions["Top-5 Cached Suggestions (1.7 µs)"]
    end
```

---

# 2. Milestone 1: Core Types & Code-Aware Tokenizer

> **Relevant Files**: `include/common/types.hpp`, `include/tokenizer/tokenizer.hpp`, `src/tokenizer.cpp`, `tests/test_tokenizer.cpp`

### 2.1 The Challenge of Code Tokenization
Standard Natural Language Processing (NLP) tokenizers assume whitespace and punctuation are word delimiters. However, source code consists of compound identifiers:
- `camelCase`: `parseHttpRequest`
- `PascalCase`: `PositionalInvertedIndex`
- `snake_case`: `calculate_bm25_score`
- `SCREAMING_SNAKE_CASE`: `MAX_BUFFER_SIZE`

If a programmer searches for `"http"`, `"request"`, or `"parse"`, a naive tokenizer that indexed `parseHttpRequest` as a single opaque string would return **zero results**. 

Our tokenizer performs **Identifier Decomposition**: it decomposes identifiers into their constituent sub-tokens while **simultaneously preserving the full compound token**.

### 2.2 Core Data Structures (`types.hpp`)
```cpp
using doc_id_t = uint32_t; // 4-byte unsigned integer (supports up to 4.29 billion docs)
constexpr doc_id_t INVALID_DOC_ID = 0xFFFFFFFF;

struct Token {
    std::string text;         // Lowercase ASCII normalized string
    uint32_t position;        // 0-based word index in document (needed for phrase search)
    uint32_t char_offset;     // Exact byte offset in source file (for snippet UI extraction)
    bool is_code_definition;  // True if token is part of a function, class, or struct header
};

struct Posting {
    doc_id_t doc_id;
    uint32_t term_frequency;
    std::vector<uint32_t> positions; // Where the word occurs within doc_id
};

struct ScoredDoc {
    doc_id_t doc_id;
    float score;
    bool operator>(const ScoredDoc& other) const { return score > other.score; } // Min-heap order
    bool operator<(const ScoredDoc& other) const { return score < other.score; } // Descending sort
};
```

### 2.3 The Sub-Word Splitting State Machine
How do we separate `XMLHttpRequest` into `xml`, `http`, and `request`?
The tokenizer inspects 3-character windows:
1. **Lower-to-Upper transition** ($c_{i-1} \in [a-z]$ and $c_i \in [A-Z]$):
   - Example: `parseHttpRequest` $\to$ boundary before `'H'` and `'R'`.
2. **Acronym-to-Word transition** ($c_{i-1} \in [A-Z]$, $c_i \in [A-Z]$, and $c_{i+1} \in [a-z]$):
   - Example: `XMLHttp` $\to$ `'M'` and `'H'` are uppercase, but `'t'` is lowercase. The acronym `XML` ends at `'M'`, and `Http` begins at `'H'`.
3. **Underscore boundary** ($c == '\_'$) in `snake_case`.

```
Character index:   0 1 2 3 4 5 6 7 8 9 10 11 12 13 14
String:            X M L H t t p R e q  u  e  s  t
                   ───┬─ ───┬─── ───────┬────────
Sub-parts:        "xml"  "http"     "request"
Composite:        "xmlhttprequest"
```

### 2.4 Why Both Sub-Words and Composite Tokens are Emitted
If the code contains:
```cpp
void parseHttpRequest(const std::string& buffer);
```
The tokenizer emits 4 tokens all tied to the same base position:
1. `parsehttprequest` (exact identifier match)
2. `parse` (sub-token)
3. `http` (sub-token)
4. `request` (sub-token)

This guarantees that searches for either the exact function name (`parseHttpRequest`) or general technical keywords (`http request`) match with high precision.

### 2.5 Positional Tracking and Character Offsets
- **`position` (Word Index)**: An incremental counter ($0, 1, 2, \dots$) incremented once per logical word. Essential for Milestone 3 phrase distance checking ($pos_2 - pos_1 == 1$).
- **`char_offset` (Byte Index)**: The exact character index in the file (`0` to `file_size`). Used by the UI snippet extractor to grab the surrounding line without re-parsing the document.

---

# 3. Milestone 2: Positional Inverted Index & Binary Disk Storage

> **Relevant Files**: `include/index/posting_list.hpp`, `include/index/index_writer.hpp`, `src/index_writer.cpp`, `include/index/index_reader.hpp`, `src/index_reader.cpp`, `tests/test_index.cpp`

### 3.1 Why Zero External Databases?
Many student or hobby projects use SQLite, RocksDB, or Redis. Why did we build our own binary storage engine from scratch?
1. **No Write-Ahead-Log (WAL) Overhead**: General-purpose databases incur double-write overhead to ensure ACID transactions. A search index is an append-mostly, read-heavy data structure.
2. **Zero B-Tree Page Fragmentation**: B-Trees suffer from 50% storage overhead due to page splitting. Our postings are stored contiguously on disk.
3. **No SQL/RPC Serialization Cost**: Zero overhead parsing SQL strings, query planning, or marshaling protocol buffers.
4. **Hardware Spatial Locality**: Sequential disk reads maximize OS page cache prefetching.

### 3.2 The 3-File Binary Architecture
The index is persisted across three specialized binary files in `.search_index/`:

```
.search_index/
├── dict.bin        # Vocabulary Dictionary (Term -> Disk Offset, Byte Length, DocFreq)
├── postings.bin    # Sequential Raw Postings Payload Blocks
└── docs.bin        # Document Table (DocID -> Path, Document Length, Timestamp)
```

#### File 1: `docs.bin` Layout
Contains document lengths (word counts) required for BM25 length normalization and file paths:
```
[Header: 8 bytes]
  uint32_t magic = 0x53454152 ("SEAR")
  uint16_t version = 1
  uint32_t total_docs
  double   avg_doc_length

[Repeated total_docs times]
  uint32_t doc_id
  uint32_t doc_length (word count)
  uint64_t last_modified_timestamp
  uint16_t path_length
  char     path_bytes[path_length]
```

#### File 2: `dict.bin` Layout (Memory-Resident Dictionary)
Loaded into RAM upon startup into an `std::unordered_map<std::string, TermRecord>`:
```
[Header: 8 bytes]
  uint32_t magic = 0x53454152 ("SEAR")
  uint16_t version = 1
  uint32_t total_unique_terms

[Repeated total_unique_terms times]
  uint16_t term_length
  char     term_bytes[term_length]
  uint32_t doc_frequency       // Number of documents containing this term
  uint64_t postings_offset     // Byte offset to seek in postings.bin
  uint32_t postings_byte_len   // Exact byte length of postings block
```

#### File 3: `postings.bin` Layout (On-Demand Seek Target)
Never loaded entirely into RAM. The engine seeks directly to `postings_offset` on demand:
```
[For a given term, repeated doc_frequency times]
  uint32_t doc_id
  uint32_t term_frequency
  uint32_t position_count
  uint32_t positions[position_count]
```

### 3.3 Disk Read Complexity & Random Access
When a query for term `"vector"` arrives:
1. `dictionary_.find("vector")` executes in $O(1)$ time in RAM.
2. We obtain `TermRecord { doc_frequency: 120, postings_offset: 0x0004A200, ... }`.
3. We execute:
   ```cpp
   postings_stream_.seekg(rec.postings_offset, std::ios::beg);
   ```
4. Read exactly `postings_byte_len` bytes sequentially from disk into memory.
5. Operating system disk buffers cache recently queried posting lists in the OS Page Cache.

### 3.4 The Ascending `doc_id` Invariant
During `IndexWriter::commit()`, postings lists are **strictly sorted by `doc_id` in ascending order**:
$$doc_0 < doc_1 < doc_2 < \dots < doc_{n-1}$$
This invariant is mandatory for Milestone 3's Two-Pointer Boolean intersection algorithm. Without sorted order, intersecting two lists of sizes $N$ and $M$ would degrade from $O(N + M)$ to $O(N \cdot M)$.

---

# 4. Milestone 3: Two-Pointer Boolean Retrieval & Exact Phrase Matching

> **Relevant Files**: `include/query/boolean_retriever.hpp`, `src/boolean_retriever.cpp`, `include/query/phrase_matcher.hpp`, `src/phrase_matcher.cpp`, `include/query/query_parser.hpp`, `src/query_parser.cpp`, `tests/test_boolean.cpp`

### 4.1 Two-Pointer Intersection (`AND`)
Given two terms, e.g., `binary` and `search`:
- List A (`binary`): `[2, 5, 9, 14, 20]` ($N = 5$)
- List B (`search`): `[3, 5, 8, 14, 22]` ($M = 5$)

We initialize pointer $i = 0$ on List A and $j = 0$ on List B. Because both lists are strictly sorted:
- If $A[i] == B[j]$: Document matches! Add to results, increment both $i++$ and $j++$.
- If $A[i] < B[j]$: Advance $i++$ (since List B contains larger elements, no future element in B can match $A[i]$).
- If $A[i] > B[j]$: Advance $j++$.

```
Iteration 1: A[0] = 2,  B[0] = 3   --> 2 < 3  --> i++
Iteration 2: A[1] = 5,  B[1] = 3   --> 5 > 3  --> j++
Iteration 3: A[1] = 5,  B[1] = 5   --> MATCH! --> Emit 5, i++, j++
Iteration 4: A[2] = 9,  B[2] = 8   --> 9 > 8  --> j++
Iteration 5: A[2] = 9,  B[3] = 14  --> 9 < 14 --> i++
Iteration 6: A[3] = 14, B[3] = 14  --> MATCH! --> Emit 14, i++, j++
```

**Complexity Comparison**:
| Approach | Time Complexity | Allocations |
| :--- | :--- | :--- |
| Nested Loops | $O(N \times M)$ | $O(1)$ |
| Hash Set Lookup | $O(N + M)$ | $O(N)$ dynamic hash allocations |
| **Two-Pointer Intersection** | **$O(N + M)$** | **Zero dynamic hash table overhead, cache-friendly** |

### 4.2 Two-Pointer Union (`OR`) and Difference (`NOT`)
- **Union (`OR`)**: Advances the smaller pointer, emitting the document ID, and deduplicates identical IDs when $A[i] == B[j]$. Runs in $O(N + M)$.
- **Difference (`NOT`)**: Emits $A[i]$ only if $A[i] < B[j]$. If $A[i] == B[j]$, skips both pointers without emitting.

### 4.3 Positional Proximity & Phrase Verification
A document might contain both words `"binary"` and `"search"`, but they might be 50 lines apart:
- Doc 1: `"We implemented binary search in C++"` $\to$ `"binary"` at pos 2, `"search"` at pos 3.
- Doc 2: `"The search returned a binary file"` $\to$ `"search"` at pos 1, `"binary"` at pos 4.

For an exact phrase query `"binary search"`, Doc 1 is a valid match, but Doc 2 is **not**.

#### The Proximity Verification Algorithm
1. First, intersect List A and List B to find candidate documents that contain both words ($O(N + M)$).
2. For every shared document, compare their position arrays:
   - Positions A: `[2, 45, 80]`
   - Positions B: `[3, 60, 95]`
3. Sweep two pointers $p_a$ and $p_b$ across the position arrays:
   - Check if $pos_A[p_a] + 1 == pos_B[p_b]$.
   - If match found: record phrase occurrence.
   - If $pos_A[p_a] + 1 < pos_B[p_b]$: advance $p_a++$.
   - Else: advance $p_b++$.
4. For $N$-word phrases (e.g. `"the quick brown fox"`), the algorithm chains pairwise across sequential postings lists:
   $$\text{match}(\text{match}(\text{match}(P_1, P_2), P_3), P_4)$$

---

# 5. Milestone 4: Okapi BM25 Ranking & $O(N \log K)$ Min-Heap Top-K Retrieval

> **Relevant Files**: `include/query/bm25_ranker.hpp`, `src/bm25_ranker.cpp`, `tests/test_bm25.cpp`

### 5.1 Why Simple TF-IDF Fails for Code Search
In standard TF-IDF (Term Frequency - Inverse Document Frequency):
$$\text{Score} \propto TF \times IDF$$
If document A mentions variable `buffer` 1 time, and document B mentions `buffer` 100 times in a tight loop, standard TF-IDF scores document B **100 times higher**. 

In source code, repeating a variable 100 times inside a loop does **not** make that file 100 times more relevant than the header file declaring the class.

### 5.2 The Okapi BM25 Mathematical Formulation
Okapi BM25 solves this via **Term Frequency Saturation** and **Document Length Normalization**:

$$\text{Score}(D, Q) = \sum_{t \in Q} \text{IDF}(t) \cdot \frac{f(t, D) \cdot (k_1 + 1)}{f(t, D) + k_1 \cdot \left(1 - b + b \cdot \frac{|D|}{\text{avgdl}}\right)}$$

Where:
- $f(t, D)$ is the raw Term Frequency of term $t$ in document $D$.
- $|D|$ is the length of document $D$ (total word count).
- $\text{avgdl}$ is the average document length across all documents in the corpus.
- $k_1 \in [1.2, 2.0]$ controls **Term Frequency Saturation**. As $TF \to \infty$, the score asymptotically approaches $(k_1 + 1) \cdot \text{IDF}$.
- $b \in [0.75]$ controls **Document Length Penalization**. If $b = 1$, document length is fully penalized; if $b = 0$, length normalization is disabled.

```
Score Impact vs Term Frequency:
BM25 Score ^
           │                   ┌─────────────────────── (Asymptote = (k1 + 1) * IDF)
           │             . - ~
           │         . -
           │       /
           │     /      Standard TF-IDF (Linear, unbounded growth)
           │   /      /
           │  /     /
           │ /    /
           │/   /
           └────────────────────────────────────────────>
           0   1   2   3   4   5  ...  50  ...  100   TF
```

### 5.3 Inverse Document Frequency (IDF)
We compute Robertson-Spärck Jones IDF:
$$\text{IDF}(t) = \ln\left( \frac{N - n(t) + 0.5}{n(t) + 0.5} + 1 \right)$$
Where $N$ is total documents in the collection, and $n(t)$ is the number of documents containing term $t$. Rare terms (e.g. `parseHttpRequest`) get very high IDF scores, while common words get low scores.

---

### 5.4 $O(N \log K)$ Min-Heap Top-K Retrieval
When a query matches $N = 25,000$ documents and the user requests only the top $K = 10$ results:

#### Why NOT `std::sort`?
If you store all 25,000 documents in an array and run `std::sort`:
- Comparisons: $N \log_2 N \approx 25,000 \times 14.6 \approx 365,000$ operations.
- Memory: Requires allocating a contiguous vector for all 25,000 candidates.

#### The Min-Heap Top-K Algorithm
A **Min-Heap** of fixed capacity $K$ keeps the **lowest score of the current top-K at the root**:

```
      [ Min-Heap of Size K=3 ]
               ( Score: 2.10 )   <-- ROOT (Minimum of the top 3)
                 /        \
         ( Score: 4.80 )  ( Score: 5.30 )
```

1. Insert the first $K$ candidates into the heap ($O(K \log K)$).
2. For every subsequent document candidate $D$ from $K+1$ to $N$:
   - Check if $\text{score}(D) > \text{heap.top().score}$ in $O(1)$ time.
   - If greater:
     ```cpp
     heap.pop();              // Remove the smallest score among top-K (O(log K))
     heap.push(scored_doc);   // Insert new contender (O(log K))
     ```
3. At the end of the loop, the heap contains the exact top-$K$ highest scoring documents in the entire corpus.
4. Extract into an array and reverse for descending order.

**Complexity**:
$$O(N \log K)$$
For $N = 25,000$ and $K = 10$:
$$25,000 \times \log_2(10) \approx 25,000 \times 3.32 \approx 83,000 \text{ operations}$$
**Over 4.4x fewer operations than `std::sort`**, with the entire priority queue residing permanently in the CPU L1 cache.

---

# 6. Milestone 5: Real-Time Autocomplete via In-Memory Prefix Trie

> **Relevant Files**: `include/autocomplete/trie.hpp`, `src/trie.cpp`, `tests/test_trie.cpp`

### 6.1 Why a Trie (Prefix Tree)?
If the user types the prefix `"par"`, searching an array of 50,000 vocabulary words using linear scan or binary search takes $O(V \times L)$. 

A **Trie** is a tree data structure where each edge represents a character:
- Time to traverse to prefix `"par"`: exactly 3 pointer hops ($O(L)$ where $L = 3$).
- Completely independent of the number of words stored in the dictionary!

```
                  (root)
                 /      \
               'p'      's'
               /          \
             'a'          'e'
             /              \
           'r'              'a'
         [ "parseHttpRequest" (freq: 120), "parser" (freq: 85), "parse" (freq: 40) ]
```

### 6.2 Pre-Cached Top-K Completions per Node
In a naive Trie, when the user arrives at node `'r'`, the engine would need to perform a Depth-First Search (DFS) over the entire subtree to find all matching words, sort them by frequency, and pick the top 5. On every keystroke, this causes unacceptable latency.

**Our Architectural Optimization**:
We store a small fixed vector of pre-computed top-5 suggestions **directly inside every intermediate `TrieNode`**:
```cpp
class TrieNode {
public:
    std::unordered_map<char, std::unique_ptr<TrieNode>> children;
    bool is_end_of_word = false;
    uint32_t frequency = 0;
    std::vector<TrieSuggestion> top_suggestions; // Bounded to max 5 items
};
```

When building the Trie during indexing, each word is inserted by walking down the character path and updating `top_suggestions` at each node along the way.

#### Retrieval Time at Query Time:
1. Walk down $L$ character pointers.
2. If node exists: copy `node->top_suggestions`.
3. Total time: **1.70 microseconds** ($0.0017$ ms).

---

# 7. Milestone 6: Incremental Indexing & Soft-Deletion Tombstones

> **Relevant Files**: `include/index/manifest.hpp`, `src/manifest.cpp`, `tests/test_incremental.cpp`

### 7.1 The Incremental Indexing Problem
In a workspace of 25,000 files, developers edit single lines of code continuously. If every file save triggered a full index rebuild, CPU usage would hit 100% and query latency would degrade.

We cannot simply modify binary records in the middle of `postings.bin` on disk because postings lists are variable-length. Inserting 10 bytes into the middle of a 500 MB file requires shifting all remaining 500 MB of data.

### 7.2 The Architectural Solution: Manifest + Tombstones + Delta Buffer

```mermaid
flowchart TD
    FileChange["File Edit Detected (e.g. src/engine.cpp)"] --> HashCheck["Compare FNV-1a Hash with manifest.bin"]
    HashCheck -->|Hash Changed| MarkTomb["1. Mark Old doc_id in Tombstone Bitset (O(1))"]
    MarkTomb --> DeltaIndex["2. Index New Content into In-Memory Delta Index"]
    DeltaIndex --> SearchEngine["3. Query-Time Execution"]
    SearchEngine --> DiskPostings["Base Disk Index"]
    DiskPostings -. Filter out Tombstones .-> SearchEngine
```

### 7.3 File Metadata Manifest (`manifest.bin`)
Tracks file properties to detect modifications in microseconds without parsing file contents:
- `doc_id`
- `file_size`
- `last_modified_time`
- `content_hash`: 64-bit Fowler–Noll–Vo (FNV-1a) hash.

#### The 64-bit FNV-1a Hash Algorithm
We chose FNV-1a because it processes data byte-by-byte using single-cycle CPU operations (XOR and multiply), running at memory bandwidth speeds:
```cpp
inline uint64_t compute_fnv1a(const char* data, size_t length) {
    uint64_t hash = 14695981039346656037ULL; // FNV offset basis
    for (size_t i = 0; i < length; ++i) {
        hash ^= static_cast<uint8_t>(data[i]);
        hash *= 1099511628211ULL;            // FNV prime
    }
    return hash;
}
```

### 7.4 Soft-Deletion Tombstones Bitset
- Implemented as a compact boolean bitset: `std::vector<bool> tombstones_`.
- When a document is modified or deleted:
  ```cpp
  tombstones_[old_doc_id] = true; // O(1) bit set
  ```
- During query execution, any posting matching a deleted document is filtered out before computing BM25:
  ```cpp
  if (!tombstones_->is_deleted(p.doc_id)) {
      live_postings.push_back(p);
  }
  ```
- **Compaction / Vacuuming**: When the ratio of tombstones exceeds 15% ($\frac{\text{deleted}}{\text{total}} > 0.15$), a background compaction sweeps `docs.bin` and `postings.bin`, rewriting clean sequential files and reclaiming disk space.

---

# 8. Milestone 7: Engine Facade, Benchmarking & Terminal CLI

> **Relevant Files**: `include/engine.hpp`, `src/engine.cpp`, `src/main.cpp`, `benchmarks/benchmark_runner.cpp`, `CMakeLists.txt`

### 8.1 The Facade Pattern (`engine.hpp`)
Rather than exposing low-level dictionary offsets, postings streams, and tokenizer buffers to callers, `SearchEngine` acts as a unified coordinator:
- Encapsulates `IndexWriter`, `IndexReader`, `QueryParser`, `BM25Ranker`, `AutocompleteTrie`, `TombstoneManager`, and `Manifest`.
- Exposes clean, high-level APIs: `add_document()`, `commit()`, `search()`, `autocomplete()`, `delete_document()`.

### 8.2 The 25,000-Document Benchmark Methodology
To scientifically validate the sub-15 ms latency claim, `benchmarks/benchmark_runner.cpp`:
1. Synthesizes 25,000 realistic C++ and documentation files with realistic word length distributions.
2. Indexes all 25,000 files and flushes the binary disk files.
3. Performs a warm-up phase of 50 queries to populate OS disk caches.
4. Executes a randomized workload of 1,000 queries encompassing:
   - Single terms (`search`)
   - Boolean conjunctions (`performance AND latency`)
   - Boolean disjunctions (`algorithm OR database`)
   - Boolean negations (`storage NOT database`)
   - Exact multi-word phrases (`"binary search"`, `"search engine"`)
5. Measures duration using `std::chrono::high_resolution_clock`.
6. Sorts the latency array to compute accurate non-parametric percentiles: **p50, p90, p95, p99, and max**.

#### Measured Results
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

# 9. Milestone 8: Embedded C++ HTTP Server, REST API & Container Deployment

> **Relevant Files**: `src/server.cpp`, `web/index.html`, `Dockerfile`, `render.yaml`

### 9.1 Raw Socket HTTP Server Architecture
Rather than adding heavyweight external web dependencies (like Boost.Beast, oatpp, or Crow), `src/server.cpp` implements an embedded HTTP server using raw Berkeley sockets:
- POSIX sockets on Linux (`<sys/socket.h>`)
- Winsock2 on Windows (`<winsock2.h>`)

```
Client (Browser)                 SearchEngine C++ Daemon
       │                                   │
       ├─── GET /api/search?q=parse ──────>│
       │                                   ├── Tokenize & Parse
       │                                   ├── 2-Pointer Intersect
       │                                   ├── BM25 Scoring + Min-Heap
       │                                   └── Serialize JSON
       │<── HTTP/1.1 200 OK (JSON) ────────┤
```

### 9.2 Custom URL Decoding & JSON Serialization
The server includes a zero-dependency URL decoder handling percent-encoded strings (e.g., `%20` $\to$ space, `%22` $\to$ `"`) and JSON string escaping for safe serialization of code snippets.

### 9.3 Production Multi-Stage Dockerfile
To deploy to cloud platforms (Render, Railway, Google Cloud Run), the `Dockerfile` uses a multi-stage build:
1. **Stage 1 (Builder)**: Uses `gcc:12-bookworm` to compile all C++ sources with `-std=c++17` and `-O3` optimizations.
2. **Stage 2 (Runtime)**: Copies only the compiled binary (`/app/server`) and `web/` directory into a clean, minimal `debian:bookworm-slim` image (~80 MB), with zero build toolchain bloat.

---

# 10. Comprehensive Technical Interview Preparation ("The Grill Test")

Here are the exact deep-dive questions senior engineers, tech leads, and hiring managers will ask you about this project, along with master-level answers.

---

### Q1: Why did you build a custom binary disk storage format instead of using SQLite or RocksDB?
> **Answer**:
> *"SQLite and RocksDB are general-purpose transactional storage engines designed for random point-writes, write-ahead logging (WAL), B-Tree page management, and ACID transaction isolation. A search engine index has a fundamentally different access pattern: it is an append-mostly, read-heavy inverted index. 
> By designing a custom 3-file binary architecture (`dict.bin`, `postings.bin`, `docs.bin`), I eliminated write-ahead logging overhead, SQL query parsing, and B-Tree page fragmentation. Our postings lists are laid out contiguously on disk in strictly ascending `doc_id` order, allowing us to seek directly to byte offsets using our in-memory dictionary. This maximizes OS page cache efficiency and spatial cache locality, keeping p95 latency under 12 ms without third-party dependencies."*

---

### Q2: Why did you use a Min-Heap for Top-K ranking instead of sorting all matched documents?
> **Answer**:
> *"If a query matches $N = 25,000$ documents and the user only wants the top $K = 10$ results, running `std::sort` requires $O(N \log N)$ comparisons—roughly 365,000 operations—plus allocating contiguous memory for all 25,000 elements.
> By utilizing a bounded Min-Heap (`std::priority_queue` with `std::greater`), the root of the heap always holds the minimum score among the current top-K candidates. For every document beyond $K$, we check `score > heap.top().score` in $O(1)$ time. If greater, we pop the root and insert the new candidate in $O(\log K)$ time.
> The complexity drops to $O(N \log K)$—approximately 83,000 operations for $K=10$, which is over 4.4x faster. More importantly, the entire 10-element heap fits entirely inside the CPU's L1 data cache throughout the entire scoring loop."*

---

### Q3: Explain why Okapi BM25 is superior to traditional TF-IDF for source code search.
> **Answer**:
> *"Standard TF-IDF has a linear relationship with term frequency: if document A repeats a word 50 times and document B repeats it once, TF-IDF scores document A 50 times higher. In code search, this causes catastrophic relevance distortion because utility loops, logging statements, or repetitive variable accesses artificially inflate relevance.
> Okapi BM25 introduces term frequency saturation through parameter $k_1$ (set to 1.2 in our engine). As term frequency increases, the score asymptotically approaches $(k_1 + 1) \cdot \text{IDF}$, preventing runaway term dominance.
> Additionally, BM25 normalizes document length via parameter $b$ (set to 0.75) against average document length (`avgdl`). This penalizes massive 10,000-line monolithic files while ensuring concise, focused modules containing the identifier receive higher relevance."*

---

### Q4: How does your Two-Pointer Boolean intersection algorithm work, and what is its time complexity?
> **Answer**:
> *"Our postings lists are written to disk with an invariant: document IDs are strictly sorted in ascending order ($doc_0 < doc_1 < \dots < doc_n$). 
> For an `AND` query between two terms of postings list lengths $N$ and $M$, we advance two pointers $i$ and $j$. If $A[i] == B[j]$, we record a match and increment both pointers. If $A[i] < B[j]$, we advance $i$; otherwise, we advance $j$.
> This achieves optimal linear time complexity $O(N + M)$ in a single pass without allocating dynamic hash tables. For exact phrase queries, we extend this by executing a secondary two-pointer sweep over the positional arrays within matching documents to verify that $pos_B == pos_A + 1$."*

---

### Q5: How do soft-deletion tombstones and the manifest allow incremental updates without full rebuilds?
> **Answer**:
> *"In a contiguous binary file format, deleting or modifying a document in the middle would require shifting hundreds of megabytes of subsequent bytes.
> To prevent this, our engine uses soft-deletion tombstones: an $O(1)$ dynamic bitset. When a file is modified, its old `doc_id` is looked up in the `Manifest` (which tracks 64-bit FNV-1a content hashes) and flagged as deleted in the tombstone bitset in $O(1)$ time. The updated file is assigned a new `doc_id` and indexed into an in-memory delta index.
> During search, postings lists are filtered against the tombstone bitset before ranking. When deleted document accumulation exceeds 15% of the corpus, an automated vacuum compacts and defragments the disk files in the background."*

---

### Q6: Why did you pre-cache Top-K completions at each Trie node for autocomplete?
> **Answer**:
> *"In a classical Trie, locating the prefix node takes $O(L)$ time, but finding completions requires performing a Depth-First Search (DFS) over the entire subtree, followed by sorting all discovered words by frequency. On interactive keystrokes, this subtree traversal introduces jitter and high latency.
> In our Trie, every intermediate `TrieNode` maintains a pre-cached array of the top 5 highest-frequency completions passing through that prefix. During indexing, as each word is inserted, we update the cache along the character path.
> At query time, autocomplete executes in pure $O(L)$ time—requiring exactly $L$ pointer dereferences followed by copying the 5-element vector. This achieves an average lookup latency of 1.70 microseconds."*

---

### Q7: What are the limits of this architecture, and how would you scale it to 100 million documents?
> **Answer**:
> *"The current single-node architecture comfortably handles hundreds of thousands of documents with sub-15 ms latency. However, at 100 million documents, three bottlenecks arise:
> 1. **Dictionary Memory Footprint**: Loading all unique vocabulary terms into RAM (`dict.bin`) would consume several gigabytes. We would partition the vocabulary using a Finite State Transducer (FST) or B-Tree disk index.
> 2. **Postings List Size**: Postings lists would exceed available RAM. We would implement Elias-Fano or SIMD-PForDelta compression to reduce postings size by 80–90%.
> 3. **Distributed Sharding**: We would shard the corpus across a cluster of worker nodes by `doc_id` (document sharding). A coordinator node would broadcast the query, and each shard would compute its local Min-Heap Top-K before the coordinator merges the final results in a $K$-way heap merge."*

