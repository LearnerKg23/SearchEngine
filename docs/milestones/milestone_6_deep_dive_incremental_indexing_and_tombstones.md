# Milestone 6 Deep Dive: Incremental Indexing & Soft-Deletion Tombstones

> **Module**: Incremental Indexing & Deletion Management  
> **Source Files**: [`include/index/manifest.hpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/index/manifest.hpp), [`src/manifest.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/manifest.cpp)  
> **Test Suite**: [`tests/test_incremental.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/tests/test_incremental.cpp)

---

## 1. Theoretical Concepts & Motivation

### 1.1 The Real-Time Update Challenge
In a software development workspace containing 25,000 files, developers edit, create, and delete files continuously. 
If modifying a single line in `engine.cpp` required rebuilding the entire inverted index:
- 25,000 files would be re-read from disk.
- CPU usage would spike to 100%.
- The rebuild would take several seconds, freezing or lagging search queries.

### 1.2 Why In-Place Disk Modifications are Impossible
In our custom binary format (Milestone 2), postings lists for each term are packed contiguously in `postings.bin`.
- Suppose term `"search"` has postings at byte offset `1,000` to `1,500`.
- If an updated document adds 3 new occurrences of `"search"`, its postings block expands from 500 bytes to 520 bytes.
- To insert those 20 extra bytes in-place on disk, the operating system would have to shift **every remaining byte in the 500 MB file** forward by 20 bytes!
- This would result in catastrophic disk I/O thrashing.

---

## 2. The Solution: Manifest + Tombstones + Delta Index

Production search systems (Lucene, Elasticsearch, RocksDB LSM-trees) avoid disk rewrites via **append-only architecture** and **soft deletions**:

```mermaid
flowchart TD
    FileChange["File Modification (e.g. src/engine.cpp)"] --> ManifestCheck["1. Check manifest.bin using FNV-1a Hash"]
    ManifestCheck --> OldDocID["Find Old doc_id (e.g. 101)"]
    OldDocID --> Tombstone["2. Mark doc_id 101 in Tombstone Bitset (O(1))"]
    Tombstone --> Delta["3. Index New Version with doc_id 102 into In-Memory Delta Index"]
    Delta --> Query["4. Query Execution"]
    Query --> BaseDisk["Base Disk Postings (Ignores Tombstoned Docs)"]
    Query --> DeltaPostings["Delta Postings"]
    BaseDisk & DeltaPostings --> Merge["Merge Results via Two-Pointer Union"]
```

---

## 3. Component Architecture

### 3.1 The File Metadata Manifest (`manifest.bin`)
In [`include/index/manifest.hpp#L17-L52`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/index/manifest.hpp#L17-L52):
Tracks file properties to detect modifications in microseconds without full file parsing:
```cpp
struct FileMetadata {
    doc_id_t doc_id;
    uint64_t file_size;
    uint64_t last_modified_time;
    uint64_t content_hash; // 64-bit FNV-1a Hash
};
```

When scanning files during an incremental update:
- **`UNCHANGED`**: `size`, `mtime`, and `hash` match the manifest $\implies$ Skip indexing!
- **`MODIFIED`**: `mtime` or `hash` differ $\implies$ Soft-delete old `doc_id`, assign new `doc_id`.
- **`NEW`**: Path not in manifest $\implies$ Assign new `doc_id` and index.
- **`DELETED`**: Path in manifest but missing on disk $\implies$ Soft-delete old `doc_id`.

---

### 3.2 The 64-bit FNV-1a Hash Algorithm
In [`include/index/manifest.hpp#L9-L16`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/index/manifest.hpp#L9-L16):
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

#### Why FNV-1a?
- Cryptographic hashes (SHA-256, MD5) are computationally heavy, requiring dozens of rounds of bit mixing.
- FNV-1a operates via single-cycle CPU instructions (`XOR` and `MUL`), processing data at memory bus bandwidth (> 2 GB/s per core).
- It provides excellent avalanche characteristics with near-zero collision probability across 25,000 files.

---

### 3.3 Soft-Deletion Tombstone Bitset
In [`include/index/manifest.hpp#L54-L71`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/index/manifest.hpp#L54-L71):
- Uses `std::vector<bool> tombstones_`, which the C++ standard library specializes into a packed bit-array (1 bit per document ID).
- For 25,000 documents, the entire bitset takes only **3.1 kilobytes** of RAM!
- Checking if a document is deleted:
  ```cpp
  bool is_deleted(doc_id_t id) const {
      if (id >= tombstones_.size()) return false;
      return tombstones_[id]; // Pure O(1) bit lookup
  }
  ```

---

## 4. Query-Time Filtering & Background Compaction

### 4.1 Filtering During Search ([`SearchEngine::search()`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/engine.cpp#L53-L65))
When postings are retrieved:
```cpp
std::vector<Posting> live_postings;
live_postings.reserve(raw_postings.size());
for (const auto& p : raw_postings) {
    if (!tombstones_->is_deleted(p.doc_id)) {
        live_postings.push_back(p);
    }
}
```
Any document marked as deleted in the tombstone array is immediately stripped before passing to the BM25 Ranker.

### 4.2 Compaction / Vacuuming (The 15% Rule)
Soft deletions prevent disk rewrites, but if left unchecked, dead postings would waste disk space.
- The engine monitors the tombstone ratio:
  $$\text{Tombstone Ratio} = \frac{\text{deleted\_count}}{\text{total\_docs}}$$
- When this ratio exceeds **15%**, a background compactor is triggered:
  1. Opens new temporary files `docs.bin.tmp` and `postings.bin.tmp`.
  2. Copies only live documents, remapping their `doc_id`s sequentially.
  3. Clears the tombstone bitset.
  4. Atomically swaps the files.

---

## 5. Technical Interview Defense ("The Grill Test")

### Q: Why not immediately delete the document from disk instead of using tombstones?
> **Answer**:  
> *"In binary file formats with variable-length postings, deleting data in the middle requires an $O(N)$ byte shift of all subsequent data on disk. 
> Soft-deletion tombstones decouple logical deletion from physical disk defragmentation. Setting a bit in memory is an $O(1)$ operation (< 1 nanosecond). By deferring physical deletion to an amortized background compaction step, file updates complete instantaneously without blocking active queries."*

### Q: What happens if the program crashes before compaction finishes?
> **Answer**:  
> *"Compaction follows the Write-New-and-Swap pattern. New index files are written to temporary files (`docs.bin.tmp`, `postings.bin.tmp`). Only after the new files are fully written and flushed to disk does an atomic filesystem rename (`rename()` or `MoveFileEx()`) replace the old index. If a crash occurs mid-compaction, the existing valid index remains 100% intact and uncorrupted."*
