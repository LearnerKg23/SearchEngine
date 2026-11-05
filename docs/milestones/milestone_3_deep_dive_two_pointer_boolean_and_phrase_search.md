# Milestone 3 Deep Dive: Two-Pointer Boolean Retrieval & Exact Phrase Search

> **Module**: Query Parsing & Boolean Retrieval Engine  
> **Source Files**: [`include/query/boolean_retriever.hpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/query/boolean_retriever.hpp), [`src/boolean_retriever.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/boolean_retriever.cpp), [`include/query/phrase_matcher.hpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/query/phrase_matcher.hpp), [`src/phrase_matcher.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/phrase_matcher.cpp), [`include/query/query_parser.hpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/include/query/query_parser.hpp), [`src/query_parser.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/query_parser.cpp)  
> **Test Suite**: [`tests/test_boolean.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/tests/test_boolean.cpp)

---

## 1. Theoretical Concepts & Motivation

Boolean search is the foundational query model of Information Retrieval. It allows users to express constraints using logical operators:
- **Conjunction (`AND`)**: Document must contain both Term A and Term B ($A \cap B$).
- **Disjunction (`OR`)**: Document must contain either Term A or Term B ($A \cup B$).
- **Negation (`NOT`)**: Document must contain Term A but not Term B ($A \setminus B$).
- **Exact Phrase (`"Term A Term B"`)**: Document must contain Term A immediately followed by Term B at position $pos_A + 1$.

In a corpus of 25,000+ files, computing these operations naively (e.g., nested loops or converting lists to hash sets) creates unacceptable latency and high memory allocation overhead.

---

## 2. The Two-Pointer Linear-Time Sweep Algorithms

Because Milestone 2 enforced the **Sorted `doc_id` Invariant**, all postings lists are strictly ordered:
$$A = [a_0 < a_1 < a_2 < \dots < a_{N-1}]$$
$$B = [b_0 < b_1 < b_2 < \dots < b_{M-1}]$$

### 2.1 Two-Pointer Intersection (`AND`) ([`boolean_retriever.cpp#L3-L28`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/boolean_retriever.cpp#L3-L28))

```mermaid
flowchart TD
    Start["Initialize i = 0, j = 0"] --> Check{"i < N && j < M ?"}
    Check -- No --> Finish["Return Result List"]
    Check -- Yes --> Compare{"A[i].doc_id == B[j].doc_id ?"}
    
    Compare -- Equal --> Match["Match Found! Emit doc_id\nCombine term frequencies & positions\ni++, j++"]
    Match --> Check

    Compare -- A[i] < B[j] --> AdvanceI["Advance i++\n(A[i] is too small to match any future B)"]
    AdvanceI --> Check

    Compare -- A[i] > B[j] --> AdvanceJ["Advance j++\n(B[j] is too small to match any future A)"]
    AdvanceJ --> Check
```

#### Step-by-Step Execution Trace:
- $A$: `[2, 5, 9, 14, 20]`
- $B$: `[3, 5, 8, 14, 22]`

| Step | Pointer $i$ | Pointer $j$ | Comparison | Action | Output List |
| :---: | :---: | :---: | :---: | :---: | :---: |
| 1 | $A[0] = 2$ | $B[0] = 3$ | $2 < 3$ | $i++$ | `[]` |
| 2 | $A[1] = 5$ | $B[0] = 3$ | $5 > 3$ | $j++$ | `[]` |
| 3 | $A[1] = 5$ | $B[1] = 5$ | $5 == 5$ | **Match!** $i++, j++$ | `[5]` |
| 4 | $A[2] = 9$ | $B[2] = 8$ | $9 > 8$ | $j++$ | `[5]` |
| 5 | $A[2] = 9$ | $B[3] = 14$| $9 < 14$| $i++$ | `[5]` |
| 6 | $A[3] = 14$| $B[3] = 14$| $14 == 14$| **Match!** $i++, j++$ | `[5, 14]` |
| 7 | $A[4] = 20$| $B[4] = 22$| $20 < 22$| $i++$ | `[5, 14]` |
| 8 | $i = 5 \ge N$| — | Loop terminates | — | **`[5, 14]`** |

**Total Comparisons**: At most $N + M$.  
**Time Complexity**: $O(N + M)$.  
**Space Complexity**: $O(\min(N, M))$ for output buffer. Zero dynamic hash allocations.

---

### 2.2 Two-Pointer Union (`OR`) ([`boolean_retriever.cpp#L30-L59`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/boolean_retriever.cpp#L30-L59))
Similar to the merge step in MergeSort:
- If $A[i] == B[j]$: emit combined document, increment both $i++$ and $j++$ (avoids duplicates!).
- If $A[i] < B[j]$: emit $A[i]$, increment $i++$.
- If $A[i] > B[j]$: emit $B[j]$, increment $j++$.
- Append any remaining elements when one list is exhausted.
- **Complexity**: $O(N + M)$ time, $O(N + M)$ space.

### 2.3 Two-Pointer Difference (`NOT`) ([`boolean_retriever.cpp#L61-L86`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/boolean_retriever.cpp#L61-L86))
Finds documents in List A that do **not** appear in List B:
- If $A[i] < B[j]$: $A[i]$ does not appear in $B$, so emit $A[i]$, increment $i++$.
- If $A[i] == B[j]$: $A[i]$ appears in $B$, so skip it! Increment both $i++$ and $j++$.
- If $A[i] > B[j]$: advance $j++$ until $B[j] \ge A[i]$.
- Append any remaining elements of List A.

---

## 3. Exact Phrase Matching (Positional Proximity)

> **File**: [`src/phrase_matcher.cpp`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/phrase_matcher.cpp)

### 3.1 Pairwise Proximity Matching
For phrase `"binary search"`, we find documents containing both words, and then sweep their position vectors:
- Let $pos_A = [2, 10, 45]$ (occurrences of `"binary"`)
- Let $pos_B = [3, 20, 80]$ (occurrences of `"search"`)

We sweep pointers $p_a$ and $p_b$:
```cpp
if (pos_a[pa] + 1 == pos_b[pb]) {
    matched_positions.push_back(pos_b[pb]);
    ++pa; ++pb;
} else if (pos_a[pa] + 1 < pos_b[pb]) {
    ++pa;
} else {
    ++pb;
}
```
At index 0: $pos_A[0] + 1 == 2 + 1 == 3 == pos_B[0] \implies \textbf{Exact phrase match!}$

### 3.2 Arbitrary N-Word Phrase Sequences
For a phrase with 3 or more words (e.g. `"the quick brown fox"`):
In [`PhraseMatcher::match_sequence()`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/phrase_matcher.cpp#L48-L62):
```cpp
std::vector<Posting> current = term_postings[0];
for (size_t k = 1; k < term_postings.size(); ++k) {
    current = match_pair(current, term_postings[k]);
    if (current.empty()) break; // Short-circuit early if phrase broken
}
return current;
```
If any intermediate sub-phrase match yields 0 documents, the loop terminates immediately without evaluating remaining words.

---

## 4. Query Parser AST & Evaluation

In [`QueryParser::execute()`](file:///c:/Users/Kushal%20Gupta/Desktop/SE/src/query_parser.cpp#L41-L91):
1. Tokenizes query into operational stream:
   `["search", "AND", "engine", "NOT", "database"]`
2. Evaluates terms left-to-right maintaining a running result set.
3. If token is quoted (`"..."`), delegates to `eval_phrase()`.
4. Otherwise, calls `eval_term()`.
5. Intersects, unions, or subtracts against the accumulator.

---

## 5. Technical Interview Defense ("The Grill Test")

### Q: Why is the two-pointer intersection faster than a hash set lookup?
> **Answer**:  
> *"Both approaches have $O(N + M)$ theoretical time complexity, but their real-world hardware performance differs dramatically:
> 1. **Cache Locality**: A sorted postings list is a contiguous vector in memory. Scanning it linearly utilizes the CPU hardware prefetcher, causing zero cache misses. A hash set scatters nodes across the heap, triggering a random memory dereference (cache miss) on every lookup.
> 2. **Memory Allocation**: Building a hash set requires allocating dynamic buckets and heap nodes. The two-pointer algorithm requires zero heap allocations beyond the final result vector."*

### Q: How would you optimize the two-pointer intersection if one list has 1,000,000 docs and the other has only 5 docs?
> **Answer**:  
> *"When list sizes are highly asymmetric ($N \ll M$), linear two-pointer scan takes $O(M)$ time. We can optimize this using **Exponential Search (Galloping Search)** followed by **Binary Search**. For each element in the small list, we gallop forward in the large list ($1, 2, 4, 8, 16, \dots$ elements) to find a bounded range, then binary search within that range. This achieves $O(N \log M)$ complexity, which is vastly faster than $O(M)$ when $N=5$ and $M=1,000,000$."*
