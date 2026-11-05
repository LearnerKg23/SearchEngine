# Milestone 2 Deep Dive: Positional Inverted Index & Persistent Binary Disk Storage

> **Module**: Storage Engine & Inverted Index  
> **Source Files**: [`include/index/posting_list.hpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/index/posting_list.hpp), [`include/index/index_writer.hpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/index/index_writer.hpp), [`src/index_writer.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/index_writer.cpp), [`include/index/index_reader.hpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/index/index_reader.hpp), [`src/index_reader.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/index_reader.cpp)  
> **Test Suite**: [`tests/test_index.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/tests/test_index.cpp)

---

## 1. Theoretical Concepts & Motivation

### 1.1 Forward Index vs. Inverted Index
To understand why search engines are so fast, we must compare the two fundamental indexing paradigms:

- **Forward Index (The Natural File System)**:
  - Document $\longrightarrow$ Words.
  - Given a document ID, you can easily read its text.
  - Finding which document contains a word requires scanning **every document in existence** ($O(N \times L)$).

- **Inverted Index (The Core of Information Retrieval)**:
  - Word $\longrightarrow$ Document Postings List.
  - For every unique word in the entire corpus, we maintain a sorted list of documents where it occurs.
  - Finding which documents contain a word takes $O(1)$ dictionary lookup time!

### 1.2 Why Positional Information is Essential
A non-positional inverted index stores only `doc_id` and `term_frequency`:
```
"binary": [(Doc 1, tf=1), (Doc 2, tf=1)]
"search": [(Doc 1, tf=1), (Doc 2, tf=1)]
```
With this data, you know both documents contain both words. But if the user searches for the exact phrase:
```
"binary search"
```
You cannot determine whether the words appear consecutively (e.g., `"binary search"`) or separated by 50 lines (e.g., `"search across binary data"`).

**The Positional Inverted Index**:
Stores the exact sequence of 0-based word offsets:
```
"binary": [(Doc 1, tf=1, pos=[3]), (Doc 2, tf=1, pos=[5])]
"search": [(Doc 1, tf=1, pos=[4]), (Doc 2, tf=1, pos=[1])]
```
Now, the engine checks:
$$pos(\text{"search"}) - pos(\text{"binary"}) == 4 - 3 == 1 \implies \text{Doc 1 is a valid match!}$$
$$pos(\text{"binary"}) - pos(\text{"search"}) == 5 - 1 == 4 \neq 1 \implies \text{Doc 2 is NOT a match!}$$

---

## 2. Why Zero External Databases? (Architectural Decision)

| Dimension | External Database (SQLite / RocksDB / LevelDB) | Custom Binary Disk Format (Our Engine) |
| :--- | :--- | :--- |
| **Write-Ahead Log (WAL)** | Every write is written twice (once to WAL, once to table) for ACID durability. | **Zero WAL overhead**: sequential append directly to disk. |
| **Page Layout** | B-Trees split pages when full, creating 50% internal fragmentation. | **Contiguous byte streams**: postings for a term are stored sequentially with 0% fragmentation. |
| **Serialization** | Marshals through SQL strings, binary codecs, or RPC layers. | **Raw binary stream serialization**: `reinterpret_cast<const char*>` directly to disk. |
| **Query Latency** | Query parsing, transaction locks, and page cache overhead. | Direct `seekg()` to pre-computed byte offsets in microseconds. |

---

## 3. The 3-File Binary Layout Specification

Instead of an opaque database container, our index uses 3 cleanly separated binary files in `.search_index/`:

```
                                [ DICTIONARY: dict.bin (Loaded in RAM) ]
  ┌───────────────┬──────────────┬──────────────────┬──────────────────┬──────────────────┐
  │ Term Len(u16) │  Term Bytes  │  Doc Freq (u32)  │ Disk Offset (u64)│ Byte Length(u32) │
  ├───────────────┼──────────────┼──────────────────┼──────────────────┼──────────────────┤
  │       6       │   "search"   │        45        │    0x00001020    │       512        │
  └───────────────┴──────────────┴──────────────────┴──────────────────┴──────────────────┘
                                                            │
                                              Points into   ▼
                                [ POSTINGS: postings.bin (Streamed from Disk) ]
  ┌─────────────────┬─────────────────┬─────────────────┬────────────────────────────────┐
  │  Doc ID (u32)   │ Term Freq (u32) │ Pos Count (u32) │ Positions array [u32, u32, ..] │
  ├─────────────────┼─────────────────┼─────────────────┼────────────────────────────────┤
  │       101       │        2        │        2        │            [4, 18]             │
  └─────────────────┴─────────────────┴─────────────────┴────────────────────────────────┘
```

### 3.1 Header Format (Common to All Binary Files)
To detect file corruption, truncated writes, or incompatible versions, every binary file begins with an 8-byte header:
- **Magic Bytes**: `0x53454152` (ASCII `"SEAR"`).
- **Format Version**: `uint16_t` (`1`).
- **Record Count**: `uint32_t` (number of terms or documents stored).

If a file does not begin with `"SEAR"`, [`IndexReader::open()`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/index_reader.cpp#L40-L45) rejects it immediately with a descriptive error.

### 3.2 File 1: `docs.bin` Layout
Stores document metadata needed by the BM25 scorer:
```
[Header: 8 bytes]
  uint32_t magic = 0x53454152
  uint16_t version = 1
  uint32_t total_docs
  double   avg_doc_length

[Per Document - repeated total_docs times]
  uint32_t doc_id
  uint32_t doc_length (total words in doc)
  uint64_t last_modified_timestamp
  uint16_t path_length
  char     path_bytes[path_length]
```

### 3.3 File 2: `dict.bin` Layout (The In-Memory Dictionary)
Loaded entirely into RAM upon startup into `std::unordered_map<std::string, TermRecord>`:
```
[Header: 8 bytes]
  uint32_t magic = 0x53454152
  uint16_t version = 1
  uint32_t total_unique_terms

[Per Term - repeated total_unique_terms times]
  uint16_t term_length
  char     term_bytes[term_length]
  uint32_t doc_frequency
  uint64_t postings_offset     // Byte offset in postings.bin
  uint32_t postings_byte_len   // Size in bytes of postings payload block
```

### 3.4 File 3: `postings.bin` Layout (On-Demand Seek Target)
`postings.bin` is **never loaded fully into memory**. It resides on disk, and the engine reads only the exact byte range requested:
```
[For term at postings_offset, repeated doc_frequency times]
  uint32_t doc_id
  uint32_t term_frequency
  uint32_t pos_count
  uint32_t positions[pos_count]
```

---

## 4. Source Code Walkthrough

### 4.1 Writing the Index ([`IndexWriter::commit()`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/index_writer.cpp#L48-L138))
When indexing completes:
1. `docs.bin` is serialized with total doc counts and average document length (`avg_dl`).
2. Two output streams are opened simultaneously: `dict_out` and `postings_out`.
3. For each unique term in `memory_index_`:
   - Sort postings by `doc_id` (mandatory invariant!).
   - Record `uint64_t offset = postings_out.tellp();`.
   - Write all postings for the term to `postings.bin`.
   - Record `uint32_t byte_len = postings_out.tellp() - offset;`.
   - Write term string, `doc_freq`, `offset`, and `byte_len` to `dict.bin`.

### 4.2 Reading on Demand ([`IndexReader::get_postings()`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/index_reader.cpp#L123-L157))
When a query executes:
1. Look up term in `dictionary_` map in $O(1)$ time.
2. If found, grab `TermRecord`.
3. Seek directly to the byte offset on disk:
   ```cpp
   postings_stream_.clear();
   postings_stream_.seekg(rec.postings_offset, std::ios::beg);
   ```
4. Read sequentially into an `std::vector<Posting>`.

---

## 5. The Invariant: Sorted `doc_id` Order

In [`IndexWriter::commit()`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/index_writer.cpp#L99-L102):
```cpp
std::sort(postings.begin(), postings.end(), [](const Posting& a, const Posting& b) {
    return a.doc_id < b.doc_id;
});
```
This single line establishes the foundational prerequisite for Milestone 3's two-pointer algorithms. Because document IDs are strictly increasing:
$$doc_0 < doc_1 < doc_2 < \dots < doc_{k-1}$$
Two postings lists can be intersected in a single linear sweep ($O(N + M)$).

---

## 6. Technical Interview Defense ("The Grill Test")

### Q: Why not keep all postings in memory? Why write to disk?
> **Answer**:  
> *"In a production search engine indexing millions of documents, postings lists easily grow to hundreds of gigabytes, far exceeding available server RAM. 
> By keeping only the dictionary (`dict.bin`) in RAM and storing postings lists on disk, our RAM consumption remains constant ($O(V)$ where $V$ is vocabulary size, typically a few megabytes). When postings are needed, we perform an $O(1)$ disk seek. Furthermore, the operating system's Page Cache automatically caches frequently queried postings lists in unused RAM, providing sub-millisecond warm read performance."*

### Q: What is the purpose of the magic bytes `0x53454152`?
> **Answer**:  
> *"Magic bytes serve as a defensive binary fingerprint. When `IndexReader` opens a file, it checks the first 4 bytes. If the file is truncated, zero-padded, or points to an incompatible file format, the reader fails gracefully with an explicit error rather than attempting to read corrupted data into memory or crashing with an unhandled segmentation fault."*
