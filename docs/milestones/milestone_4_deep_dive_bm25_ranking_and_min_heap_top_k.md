# Milestone 4 Deep Dive: Okapi BM25 Ranking & $O(N \log K)$ Min-Heap Top-K Retrieval

> **Module**: Relevance Scoring & Top-K Ranking  
> **Source Files**: [`include/query/bm25_ranker.hpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/query/bm25_ranker.hpp), [`src/bm25_ranker.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/bm25_ranker.cpp)  
> **Test Suite**: [`tests/test_bm25.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/tests/test_bm25.cpp)

---

## 1. Theoretical Concepts & Motivation

When a query matches hundreds or thousands of documents, returning an unordered list is useless to a developer. The search engine must **rank** documents so that the most relevant files appear on the first page (Top-K).

### 1.1 The Failure of Classical TF-IDF in Code Search
Classical TF-IDF computes:
$$\text{Score}(D, Q) = \sum_{t \in Q} TF(t, D) \times IDF(t)$$
This formula has two critical flaws when applied to source code:

1. **Unbounded Term Frequency (No Saturation)**:
   - If a source file repeats a variable name 100 times in a switch-case statement or loop, its TF is $100$.
   - A concise header file declaring the function might only mention the variable twice ($TF = 2$).
   - TF-IDF scores the repetitive file **50 times higher**, completely burying the actual declaration!

2. **No Document Length Normalization**:
   - A 10,000-line monolithic file will naturally contain more occurrences of any common word than a modular 50-line file, unfairly dominating search results.

---

## 2. The Okapi BM25 Mathematical Formulation

Okapi BM25 is a non-linear probabilistic relevance framework that directly resolves both flaws:

$$\text{Score}(D, Q) = \sum_{t \in Q} \text{IDF}(t) \cdot \frac{TF(t, D) \cdot (k_1 + 1)}{TF(t, D) + k_1 \cdot \left(1 - b + b \cdot \frac{|D|}{\text{avgdl}}\right)}$$

### 2.1 The Components Explained:
- $TF(t, D)$: The raw frequency of term $t$ in document $D$.
- $|D|$: The length of document $D$ in words (stored in `docs.bin`).
- $\text{avgdl}$: The average document length across the entire corpus:
  $$\text{avgdl} = \frac{\sum_{i=1}^{N} |D_i|}{N}$$

### 2.2 Parameter $k_1$ (Term Frequency Saturation)
- In our engine, $k_1 = 1.2f$ ([`bm25_ranker.hpp#L13`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/query/bm25_ranker.hpp#L13)).
- It limits the contribution of additional term occurrences:
  - Going from $TF = 0 \to 1$: massive score boost.
  - Going from $TF = 1 \to 2$: significant score boost.
  - Going from $TF = 50 \to 51$: practically **zero** score increase.
- As $TF \to \infty$, the term factor asymptotes to:
  $$\lim_{TF \to \infty} \frac{TF \cdot (k_1 + 1)}{TF + \dots} = (k_1 + 1)$$

### 2.3 Parameter $b$ (Document Length Penalization)
- In our engine, $b = 0.75f$.
- The length normalization factor is:
  $$B = 1 - b + b \cdot \frac{|D|}{\text{avgdl}}$$
  - If $|D| == \text{avgdl}$: $B = 1 - 0.75 + 0.75(1) = 1.0$ (no penalty or boost).
  - If $|D| > \text{avgdl}$ (Long document): $B > 1.0$, increasing the denominator and **lowering the score**.
  - If $|D| < \text{avgdl}$ (Short, concise document): $B < 1.0$, decreasing the denominator and **boosting the score**.

### 2.4 Robertson-Spärck Jones Inverse Document Frequency (IDF)
In [`BM25Ranker::compute_idf()`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/bm25_ranker.cpp#L11-L18):
$$\text{IDF}(t) = \ln\left( \frac{N - n(t) + 0.5}{n(t) + 0.5} + 1.0 \right)$$
Where $N$ is total documents and $n(t)$ is document frequency (`doc_freq`).
- If a word appears in almost all documents ($n(t) \approx N$), its IDF approaches $0$.
- If a word appears in only 1 document ($n(t) = 1$), its IDF is maximum.

---

## 3. The $O(N \log K)$ Min-Heap Top-K Retrieval Algorithm

Once candidate documents are scored, we must extract the $K$ highest-scoring items (typically $K = 10$).

### 3.1 The Algorithmic Dilemma: Why a MIN-Heap for MAX Scores?
Students often ask: *"If we want the highest scores, why don't we use a Max-Heap?"*
- In a **Max-Heap**, the root is the **largest** element. To know if a new score belongs in the top-$K$, you would have to inspect all leaves ($O(K)$).
- In a **Min-Heap**, the root is the **smallest element among the top-K**:

```
                  ( Score: 2.15 )   <-- ROOT = Lowest of the current Top-K!
                    /        \
            ( Score: 4.80 )  ( Score: 6.20 )
```
When document candidate $D$ arrives with score $S = 3.50$:
1. Compare $S$ against the root: `if (3.50 > 2.15)` ($O(1)$).
2. It qualifies! Pop the old minimum: `min_heap.pop();` ($O(\log K)$).
3. Insert the new candidate: `min_heap.push({id, 3.50});` ($O(\log K)$).
4. The new root becomes the next smallest contender!

### 3.2 Complexity Comparison: $O(N \log K)$ vs. $O(N \log N)$

In [`BM25Ranker::select_top_k()`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/bm25_ranker.cpp#L29-L60):
```cpp
std::priority_queue<ScoredDoc, std::vector<ScoredDoc>, std::greater<ScoredDoc>> min_heap;

for (const auto& doc : candidates) {
    if (min_heap.size() < k) {
        min_heap.push(doc);
    } else if (doc.score > min_heap.top().score) {
        min_heap.pop();
        min_heap.push(doc);
    }
}
```

Let $N = 25,000$ matching documents and $K = 10$:

| Method | Algorithm | Total Operations | Working Memory | Cache Impact |
| :--- | :--- | :--- | :--- | :--- |
| Full Sort | `std::sort` | $N \log_2 N \approx \mathbf{365,000}$ ops | Allocates vector of 25,000 items | Spills out of L1 cache |
| **Bounded Heap** | **Min-Heap Top-K** | $N \log_2 K \approx \mathbf{83,000}$ ops | **Fixed array of 10 items** | **100% L1 Cache Resident** |

**Performance Advantage**: $4.4\times$ fewer comparisons and zero large heap reallocations.

---

## 4. Technical Interview Defense ("The Grill Test")

### Q: Why do you add `+ 1.0` inside the $\ln(\dots)$ of the IDF formula?
> **Answer**:  
> *"In the original Robertson-Spärck Jones IDF formula, if a term appears in more than half the documents ($n > N/2$), the ratio inside the logarithm drops below 1.0, causing the IDF to become negative. A negative IDF means that containing the search term actually reduces the document's score! Adding `+ 1.0` guarantees that IDF is strictly non-negative ($\ge 0$) across all corpus frequencies."*

### Q: Why not use Quickselect (`std::nth_element`) which is $O(N)$ average time?
> **Answer**:  
> *"While `std::nth_element` has $O(N)$ average time, it has two major drawbacks in real-time systems:
> 1. It requires mutating the underlying array in-place, which forces allocating and copying all $N = 25,000$ elements into contiguous memory.
> 2. It has an $O(N^2)$ worst-case time complexity.
> The Min-Heap approach processes the candidate stream online in a single pass without needing all candidates in memory at once, and guarantees deterministic $O(N \log K)$ worst-case time with minimal memory footprint."*
