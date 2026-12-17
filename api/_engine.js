const fs = require('fs');
const path = require('path');

const DEFINITION_KEYWORDS = new Set([
  'class', 'struct', 'enum', 'union', 'interface', 'trait', 'namespace',
  'def', 'fn', 'function', 'func', 'void', 'int', 'float', 'double',
  'char', 'bool', 'auto', 'const', 'var', 'let', 'val', 'type'
]);

function isWordChar(ch) {
  const code = ch.charCodeAt(0);
  return (code >= 48 && code <= 57) || // 0-9
         (code >= 65 && code <= 90) || // A-Z
         (code >= 97 && code <= 122) || // a-z
         ch === '_';
}

function isUpper(ch) {
  const c = ch.charCodeAt(0);
  return c >= 65 && c <= 90;
}

function isLower(ch) {
  const c = ch.charCodeAt(0);
  return c >= 97 && c <= 122;
}

function normalize(raw) {
  return raw.replace(/_/g, '').toLowerCase();
}

function splitIdentifier(identifier) {
  const parts = [];
  if (!identifier) return parts;
  let current = '';
  for (let i = 0; i < identifier.length; i++) {
    const c = identifier[i];
    if (c === '_') {
      if (current) {
        const norm = normalize(current);
        if (norm) parts.push(norm);
        current = '';
      }
      continue;
    }
    if (i > 0 && isLower(identifier[i - 1]) && isUpper(c)) {
      if (current) {
        const norm = normalize(current);
        if (norm) parts.push(norm);
        current = '';
      }
    } else if (
      i > 0 &&
      i + 1 < identifier.length &&
      isUpper(c) &&
      isUpper(identifier[i - 1]) &&
      isLower(identifier[i + 1])
    ) {
      if (current) {
        const norm = normalize(current);
        if (norm) parts.push(norm);
        current = '';
      }
    }
    current += c;
  }
  if (current) {
    const norm = normalize(current);
    if (norm) parts.push(norm);
  }
  return parts;
}

function tokenize(content) {
  const tokens = [];
  let pos = 0;
  let nextIsDef = false;
  let i = 0;
  const n = content.length;

  while (i < n) {
    if (!isWordChar(content[i])) {
      i++;
      continue;
    }
    const start = i;
    while (i < n && isWordChar(content[i])) i++;
    const raw = content.slice(start, i);
    const lower = normalize(raw);
    if (!lower) continue;

    if (DEFINITION_KEYWORDS.has(lower)) {
      nextIsDef = true;
      tokens.push({ text: lower, position: pos++, charOffset: start, isCodeDefinition: false });
      continue;
    }

    const isDef = nextIsDef;
    nextIsDef = false;

    const subParts = splitIdentifier(raw);
    tokens.push({ text: lower, position: pos, charOffset: start, isCodeDefinition: isDef });
    if (subParts.length > 1) {
      for (const sub of subParts) {
        if (sub !== lower) {
          tokens.push({ text: sub, position: pos, charOffset: start, isCodeDefinition: isDef });
        }
      }
    }
    pos++;
  }
  return tokens;
}

function tokenizeQuery(query) {
  const terms = [];
  let i = 0;
  const n = query.length;
  while (i < n) {
    while (i < n && /\s/.test(query[i])) i++;
    if (i >= n) break;
    if (query[i] === '(' || query[i] === ')') {
      terms.push(query[i]);
      i++;
      continue;
    }
    if (query[i] === '"') {
      const start = ++i;
      while (i < n && query[i] !== '"') i++;
      const phrase = query.slice(start, i);
      if (phrase) terms.push(`"${phrase}"`);
      if (i < n && query[i] === '"') i++;
      continue;
    }
    const start = i;
    while (i < n && !/\s/.test(query[i]) && query[i] !== '"' && query[i] !== '(' && query[i] !== ')') {
      i++;
    }
    const raw = query.slice(start, i);
    if (raw === 'AND' || raw === 'OR' || raw === 'NOT') {
      terms.push(raw);
    } else {
      const norm = normalize(raw);
      if (norm) terms.push(norm);
    }
  }
  return terms;
}

function splitPhraseWords(phraseStr) {
  let clean = phraseStr;
  if (clean.length >= 2 && clean.startsWith('"') && clean.endsWith('"')) {
    clean = clean.slice(1, -1);
  }
  const words = [];
  let i = 0;
  while (i < clean.length) {
    while (i < clean.length && !isWordChar(clean[i])) i++;
    if (i >= clean.length) break;
    const start = i;
    while (i < clean.length && isWordChar(clean[i])) i++;
    const norm = normalize(clean.slice(start, i));
    if (norm) words.push(norm);
  }
  return words;
}

// Boolean & Phrase Set Operations
function intersect(listA, listB) {
  const res = [];
  let i = 0, j = 0;
  while (i < listA.length && j < listB.length) {
    if (listA[i].docId === listB[j].docId) {
      res.push({
        docId: listA[i].docId,
        tf: listA[i].tf + listB[j].tf,
        positions: listA[i].positions.concat(listB[j].positions)
      });
      i++; j++;
    } else if (listA[i].docId < listB[j].docId) {
      i++;
    } else {
      j++;
    }
  }
  return res;
}

function mergeUnion(listA, listB) {
  const res = [];
  let i = 0, j = 0;
  while (i < listA.length && j < listB.length) {
    if (listA[i].docId === listB[j].docId) {
      res.push({
        docId: listA[i].docId,
        tf: listA[i].tf + listB[j].tf,
        positions: listA[i].positions.concat(listB[j].positions)
      });
      i++; j++;
    } else if (listA[i].docId < listB[j].docId) {
      res.push(listA[i++]);
    } else {
      res.push(listB[j++]);
    }
  }
  while (i < listA.length) res.push(listA[i++]);
  while (j < listB.length) res.push(listB[j++]);
  return res;
}

function difference(listA, listB) {
  const res = [];
  let i = 0, j = 0;
  while (i < listA.length && j < listB.length) {
    if (listA[i].docId === listB[j].docId) {
      i++; j++;
    } else if (listA[i].docId < listB[j].docId) {
      res.push(listA[i++]);
    } else {
      j++;
    }
  }
  while (i < listA.length) res.push(listA[i++]);
  return res;
}

function matchPair(listA, listB) {
  const res = [];
  let i = 0, j = 0;
  while (i < listA.length && j < listB.length) {
    if (listA[i].docId === listB[j].docId) {
      const aPos = listA[i].positions;
      const bPos = listB[j].positions;
      let pa = 0, pb = 0;
      const matched = [];
      while (pa < aPos.length && pb < bPos.length) {
        if (aPos[pa] + 1 === bPos[pb]) {
          matched.push(bPos[pb]);
          pa++; pb++;
        } else if (aPos[pa] + 1 < bPos[pb]) {
          pa++;
        } else {
          pb++;
        }
      }
      if (matched.length > 0) {
        res.push({ docId: listA[i].docId, tf: matched.length, positions: matched });
      }
      i++; j++;
    } else if (listA[i].docId < listB[j].docId) {
      i++;
    } else {
      j++;
    }
  }
  return res;
}

function matchSequence(termPostings) {
  if (!termPostings.length) return [];
  if (termPostings.length === 1) return termPostings[0];
  let curr = termPostings[0];
  for (let k = 1; k < termPostings.length; k++) {
    curr = matchPair(curr, termPostings[k]);
    if (!curr.length) break;
  }
  return curr;
}

class AutocompleteTrie {
  constructor(maxCache = 5) {
    this.maxCache = maxCache;
    this.root = { children: new Map(), isEnd: false, topSuggestions: [] };
    this.totalTerms = 0;
  }

  insert(term, frequency) {
    if (!term) return;
    let curr = this.root;
    for (const ch of term.toLowerCase()) {
      if (!curr.children.has(ch)) {
        curr.children.set(ch, { children: new Map(), isEnd: false, topSuggestions: [] });
      }
      curr = curr.children.get(ch);
      const existing = curr.topSuggestions.find(s => s.term === term);
      if (existing) {
        existing.frequency = frequency;
      } else {
        curr.topSuggestions.push({ term, frequency });
      }
      curr.topSuggestions.sort((a, b) => b.frequency - a.frequency);
      if (curr.topSuggestions.length > this.maxCache) {
        curr.topSuggestions.length = this.maxCache;
      }
    }
    if (!curr.isEnd) {
      curr.isEnd = true;
      this.totalTerms++;
    }
  }

  getCompletions(prefix, limit = 5) {
    if (!prefix) return [];
    let curr = this.root;
    for (const ch of prefix.toLowerCase()) {
      if (!curr.children.has(ch)) return [];
      curr = curr.children.get(ch);
    }
    return curr.topSuggestions.slice(0, limit).map(s => s.term);
  }
}

class ServerlessSearchEngine {
  constructor(seedBase = true) {
    this.docs = new Map();       // docId -> { docId, path, length, timestamp, content }
    this.pathToId = new Map();
    this.index = new Map();      // term -> Posting[]
    this.defs = new Map();       // docId -> Set<string>
    this.tombstones = new Set();
    this.trie = new AutocompleteTrie(5);
    this.nextId = 0;
    this.avgdl = 0;
    this.k1 = 1.2;
    this.b = 0.75;
    if (seedBase) {
      this._seedCorpus();
    }
  }

  addDocument(docId, docPath, timestamp, content) {
    if (this.pathToId.has(docPath)) {
      const prevId = this.pathToId.get(docPath);
      if (prevId !== docId) this.tombstones.add(prevId);
    }
    const tokens = tokenize(content);
    this.docs.set(docId, {
      docId,
      path: docPath,
      length: tokens.length,
      timestamp,
      content
    });
    this.pathToId.set(docPath, docId);
    if (docId >= this.nextId) this.nextId = docId + 1;

    const perDoc = new Map();
    const defSet = new Set();
    for (const tok of tokens) {
      if (!tok.text) continue;
      if (tok.isCodeDefinition) defSet.add(tok.text);
      if (!perDoc.has(tok.text)) {
        perDoc.set(tok.text, []);
      }
      perDoc.get(tok.text).push(tok.position);
    }
    if (defSet.size > 0) this.defs.set(docId, defSet);

    for (const [term, positions] of perDoc.entries()) {
      if (!this.index.has(term)) this.index.set(term, []);
      this.index.get(term).push({ docId, tf: positions.length, positions });
    }
  }

  finalize() {
    let totalLen = 0;
    for (const d of this.docs.values()) totalLen += d.length;
    this.avgdl = this.docs.size > 0 ? totalLen / this.docs.size : 0;

    this.trie = new AutocompleteTrie(5);
    for (const [term, postings] of this.index.entries()) {
      postings.sort((a, b) => a.docId - b.docId);
      this.trie.insert(term, postings.length);
    }
  }

  _seedCorpus() {
    const rootDir = path.resolve(__dirname, '..');
    const filesToIndex = [
      'include/common/types.hpp',
      'include/tokenizer/tokenizer.hpp',
      'src/tokenizer.cpp',
      'include/index/posting_list.hpp',
      'include/index/index_writer.hpp',
      'src/index_writer.cpp',
      'include/index/index_reader.hpp',
      'src/index_reader.cpp',
      'include/query/boolean_retriever.hpp',
      'src/boolean_retriever.cpp',
      'include/query/phrase_matcher.hpp',
      'src/phrase_matcher.cpp',
      'include/query/query_parser.hpp',
      'src/query_parser.cpp',
      'include/query/bm25_ranker.hpp',
      'src/bm25_ranker.cpp',
      'include/autocomplete/trie.hpp',
      'src/trie.cpp',
      'include/index/manifest.hpp',
      'src/manifest.cpp',
      'include/engine.hpp',
      'src/engine.cpp',
      'src/main.cpp',
      'src/server.cpp',
      'milestones/00_MASTER_ROADMAP.md',
      'milestones/milestone_1_tokenization_and_core_types.md',
      'milestones/milestone_2_positional_inverted_index_and_storage.md',
      'milestones/milestone_3_boolean_retrieval_and_phrase_search.md',
      'milestones/milestone_4_bm25_ranking_and_min_heap_top_k.md',
      'milestones/milestone_5_trie_autocomplete.md',
      'milestones/milestone_6_incremental_indexing_and_tombstones.md',
      'milestones/milestone_7_benchmarks_and_cli.md',
      'README.md'
    ];

    let id = 0;
    for (const rel of filesToIndex) {
      const full = path.join(rootDir, rel);
      try {
        if (fs.existsSync(full)) {
          const content = fs.readFileSync(full, 'utf8');
          this.addDocument(id, rel, 1700000000 + id, content);
          id++;
        }
      } catch (_) {}
    }

    this.addDocument(
      id++,
      'algorithms/binary_search.cpp',
      1700000050,
      'template<typename T> int binary_search(const std::vector<T>& arr, T target) { int low = 0, high = arr.size() - 1; while (low <= high) { int mid = low + (high - low) / 2; if (arr[mid] == target) return mid; } return -1; }'
    );
    this.addDocument(
      id++,
      'algorithms/min_heap_top_k.cpp',
      1700000051,
      'std::priority_queue<ScoredDoc, std::vector<ScoredDoc>, std::greater<ScoredDoc>> min_heap; // O(N log K) bounded Top-K retrieval for BM25 ranking'
    );
    this.addDocument(
      id++,
      'networking/http_parser.cpp',
      1700000052,
      'void parseHttpRequest(const std::string& buffer) { std::istringstream stream(buffer); std::string method, path; stream >> method >> path; } // Fast HTTP socket handler'
    );

    this.finalize();
  }

  _allDocsPostings() {
    const res = [];
    for (const d of this.docs.values()) {
      res.push({ docId: d.docId, tf: 1, positions: [] });
    }
    res.sort((a, b) => a.docId - b.docId);
    return res;
  }

  _evalPhrase(phraseStr) {
    const words = splitPhraseWords(phraseStr);
    if (!words.length) return [];
    const termPostings = [];
    for (const w of words) {
      if (!this.index.has(w)) return [];
      termPostings.push(this.index.get(w));
    }
    return matchSequence(termPostings);
  }

  _executeBoolean(queryStr) {
    const tokens = tokenizeQuery(queryStr);
    if (!tokens.length) return [];
    const state = { pos: 0 };

    const parseFactor = () => {
      if (state.pos >= tokens.length) return [];
      const tok = tokens[state.pos];
      if (tok === 'NOT') {
        state.pos++;
        return difference(this._allDocsPostings(), parseFactor());
      }
      if (tok === '(') {
        state.pos++;
        const inner = parseOr();
        if (state.pos < tokens.length && tokens[state.pos] === ')') state.pos++;
        return inner;
      }
      if (tok === ')' || tok === 'AND' || tok === 'OR') return [];
      state.pos++;
      if (tok.length >= 2 && tok.startsWith('"') && tok.endsWith('"')) {
        return this._evalPhrase(tok);
      }
      return this.index.get(tok) || [];
    };

    const parseAnd = () => {
      let left = parseFactor();
      while (state.pos < tokens.length) {
        const tok = tokens[state.pos];
        if (tok === 'OR' || tok === ')') break;
        if (tok === 'AND') {
          state.pos++;
          left = intersect(left, parseFactor());
        } else if (tok === 'NOT') {
          state.pos++;
          left = difference(left, parseFactor());
        } else {
          left = intersect(left, parseFactor());
        }
      }
      return left;
    };

    const parseOr = () => {
      let left = parseAnd();
      while (state.pos < tokens.length && tokens[state.pos] === 'OR') {
        state.pos++;
        left = mergeUnion(left, parseAnd());
      }
      return left;
    };

    return parseOr();
  }

  _extractPositiveTerms(queryStr) {
    const tokens = tokenizeQuery(queryStr);
    const seen = new Set();
    const res = [];
    const add = (t) => {
      if (t && !seen.has(t)) {
        seen.add(t);
        res.push(t);
      }
    };
    let negateNext = false;
    let parenNegDepth = 0;
    let parenDepth = 0;

    for (const tok of tokens) {
      if (tok === '(') {
        parenDepth++;
        if (negateNext && parenNegDepth === 0) {
          parenNegDepth = parenDepth;
          negateNext = false;
        }
        continue;
      }
      if (tok === ')') {
        if (parenNegDepth === parenDepth) parenNegDepth = 0;
        if (parenDepth > 0) parenDepth--;
        continue;
      }
      if (tok === 'AND' || tok === 'OR') {
        negateNext = false;
        continue;
      }
      if (tok === 'NOT') {
        negateNext = true;
        continue;
      }
      const isNeg = negateNext || parenNegDepth > 0;
      negateNext = false;
      if (isNeg) continue;
      if (tok.length >= 2 && tok.startsWith('"') && tok.endsWith('"')) {
        for (const w of splitPhraseWords(tok)) add(w);
      } else {
        add(tok);
      }
    }
    return res;
  }

  _computeIdf(term) {
    const postings = this.index.get(term);
    const N = this.docs.size;
    if (!postings || !postings.length || !N) return 0;
    const n = postings.length;
    return Math.log((N - n + 0.5) / (n + 0.5) + 1.0);
  }

  _scoreTerm(tf, docLen, idf) {
    if (!tf || this.avgdl <= 0) return 0;
    const lenNorm = 1 - this.b + this.b * (docLen / this.avgdl);
    return idf * ((tf * (this.k1 + 1)) / (tf + this.k1 * lenNorm));
  }

  _extractSnippet(doc, queryTerms) {
    const lines = doc.content.split(/\r?\n/);
    let firstMatch = '';
    let firstDef = '';
    let firstNonEmpty = '';

    for (const rawLine of lines) {
      const trimmed = rawLine.trim();
      if (!trimmed) continue;
      if (!firstNonEmpty && trimmed.length > 5) firstNonEmpty = trimmed;

      const lower = trimmed.toLowerCase();
      const matches = queryTerms.some(t => t && lower.includes(t));
      const isDef = /\b(class|struct|void|bool|float|template)\b/.test(trimmed);

      if (matches && isDef) {
        return trimmed.length > 140 ? trimmed.slice(0, 137) + '...' : trimmed;
      }
      if (matches && !firstMatch) firstMatch = trimmed;
      if (isDef && !firstDef) firstDef = trimmed;
    }

    const chosen = firstMatch || firstDef || firstNonEmpty || `// Source: ${doc.path}`;
    return chosen.length > 140 ? chosen.slice(0, 137) + '...' : chosen;
  }

  search(queryStr, k = 10) {
    const rawPostings = this._executeBoolean(queryStr);
    const live = rawPostings.filter(p => !this.tombstones.has(p.docId));
    if (!live.length) return [];

    const posTerms = this._extractPositiveTerms(queryStr);
    const candidateMap = new Map(live.map(p => [p.docId, 0]));

    if (posTerms.length <= 1) {
      const t = posTerms[0];
      const idf = t ? (this._computeIdf(t) || 1.0) : 1.0;
      for (const p of live) {
        const doc = this.docs.get(p.docId);
        let s = this._scoreTerm(p.tf, doc ? doc.length : 1, idf);
        if (t && this.defs.get(p.docId)?.has(t)) s *= 1.5;
        candidateMap.set(p.docId, s);
      }
    } else {
      for (const term of posTerms) {
        const idf = this._computeIdf(term);
        if (idf <= 0) continue;
        const postings = this.index.get(term) || [];
        for (const tp of postings) {
          if (!candidateMap.has(tp.docId)) continue;
          const doc = this.docs.get(tp.docId);
          let s = this._scoreTerm(tp.tf, doc ? doc.length : 1, idf);
          if (this.defs.get(tp.docId)?.has(term)) s *= 1.5;
          candidateMap.set(tp.docId, candidateMap.get(tp.docId) + s);
        }
      }
    }

    const scored = live.map(p => {
      let score = candidateMap.get(p.docId) || 0;
      if (score <= 0) {
        const doc = this.docs.get(p.docId);
        score = this._scoreTerm(p.tf, doc ? doc.length : 1, 1.0);
      }
      return { docId: p.docId, score };
    });

    scored.sort((a, b) => b.score - a.score);
    const topK = scored.slice(0, k);

    return topK.map(item => {
      const doc = this.docs.get(item.docId);
      const isDef = posTerms.some(t => this.defs.get(item.docId)?.has(t));
      return {
        doc_id: item.docId,
        path: doc.path,
        score: Number(item.score.toFixed(4)),
        is_definition: isDef,
        snippet: this._extractSnippet(doc, posTerms)
      };
    });
  }

  autocomplete(prefix, limit = 5) {
    return this.trie.getCompletions(prefix, limit);
  }

  deleteDocument(docId) {
    if (this.docs.has(docId)) {
      this.tombstones.add(docId);
      return true;
    }
    return false;
  }

  ingestDocument(docPath, content) {
    const id = this.nextId++;
    this.addDocument(id, docPath, Math.floor(Date.now() / 1000), content);
    this.finalize();
    return id;
  }

  stats() {
    const liveDocs = [];
    const fileTypes = {};
    for (const d of this.docs.values()) {
      if (this.tombstones.has(d.docId)) continue;
      liveDocs.push({
        doc_id: d.docId,
        path: d.path,
        length: d.length,
        timestamp: d.timestamp
      });
      const dot = d.path.lastIndexOf('.');
      const ext = dot !== -1 ? d.path.slice(dot) : 'other';
      fileTypes[ext] = (fileTypes[ext] || 0) + 1;
    }
    liveDocs.sort((a, b) => a.doc_id - b.doc_id);
    return {
      total_documents: liveDocs.length,
      deleted_documents: this.tombstones.size,
      vocabulary_size: this.trie.totalTerms,
      avg_doc_length: Number(this.avgdl.toFixed(2)),
      file_types: fileTypes,
      documents: liveDocs
    };
  }
}

let baseSingleton = null;
function getBaseEngine() {
  if (!baseSingleton) baseSingleton = new ServerlessSearchEngine(true);
  return baseSingleton;
}

function getEngineWithDelta(delta) {
  const base = getBaseEngine();
  const added = Array.isArray(delta?.added) ? delta.added : [];
  const deleted = Array.isArray(delta?.deleted) ? delta.deleted : [];
  if (added.length === 0 && deleted.length === 0) {
    return base;
  }

  const clone = new ServerlessSearchEngine(false);
  clone.nextId = base.nextId;
  for (const [id, d] of base.docs.entries()) {
    clone.docs.set(id, d);
  }
  for (const [p, id] of base.pathToId.entries()) {
    clone.pathToId.set(p, id);
  }
  for (const [term, postings] of base.index.entries()) {
    clone.index.set(term, postings.slice());
  }
  for (const [id, defSet] of base.defs.entries()) {
    clone.defs.set(id, new Set(defSet));
  }
  for (const item of added) {
    if (item && typeof item.path === 'string' && typeof item.content === 'string') {
      const id = clone.nextId++;
      clone.addDocument(id, item.path, item.timestamp || Math.floor(Date.now() / 1000), item.content);
    }
  }
  for (const id of deleted) {
    const numId = Number(id);
    if (Number.isFinite(numId) && clone.docs.has(numId)) {
      clone.tombstones.add(numId);
    }
  }
  clone.finalize();
  return clone;
}

module.exports = { getEngine: getBaseEngine, getEngineWithDelta };
