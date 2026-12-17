#include "engine.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <sstream>

SearchEngine::SearchEngine(std::string index_dir)
    : index_dir_(std::move(index_dir)), tokenizer_(false) {
    writer_ = std::make_unique<IndexWriter>(index_dir_);
    reader_ = std::make_unique<IndexReader>(index_dir_);
    trie_ = std::make_unique<AutocompleteTrie>(5);
    tombstones_ = std::make_unique<TombstoneManager>(index_dir_ + "/tombstones.bin");
    manifest_ = std::make_unique<Manifest>(index_dir_ + "/manifest.bin");
}

SearchEngine::~SearchEngine() = default;

void SearchEngine::add_document(doc_id_t doc_id, const std::string& path, 
                                uint64_t timestamp, const std::string& content) {
    if (is_loaded_ && !writer_hydrated_) {
        writer_->import_from(*reader_);
        writer_hydrated_ = true;
    }

    // If re-indexing an existing path, soft-delete its previous doc_id
    if (manifest_->has_file(path)) {
        doc_id_t prev_id = manifest_->get_doc_id(path);
        if (prev_id != INVALID_DOC_ID && prev_id != doc_id) {
            tombstones_->mark_deleted(prev_id);
        }
    }

    auto tokens = tokenizer_.tokenize(content);
    writer_->add_document(doc_id, path, timestamp, tokens);
    inline_contents_[doc_id] = content;

    uint64_t hash = compute_fnv1a(content.data(), content.size());
    manifest_->record_file(path, doc_id, content.size(), timestamp, hash);
}

bool SearchEngine::commit() {
    if (!writer_->commit()) {
        return false;
    }
    manifest_->save();
    tombstones_->save();
    writer_hydrated_ = false;
    return load();
}

bool SearchEngine::load() {
    if (!reader_->open()) {
        return false;
    }

    parser_ = std::make_unique<QueryParser>(*reader_);
    ranker_ = std::make_unique<BM25Ranker>(*reader_);

    // Rebuild in-memory Trie from persistent dictionary
    trie_->clear();
    auto all_terms = reader_->get_all_terms();
    for (const auto& term : all_terms) {
        trie_->insert(term, reader_->get_doc_frequency(term));
    }

    tombstones_->load();
    manifest_->load();
    is_loaded_ = true;
    return true;
}

std::vector<SearchResult> SearchEngine::search(const std::string& query_str, size_t k) {
    if (!is_loaded_ && !load()) {
        return {};
    }

    // 1. Boolean and phrase retrieval
    auto raw_postings = parser_->execute(query_str);

    // 2. Filter out tombstoned (soft-deleted) documents
    std::vector<Posting> live_postings;
    live_postings.reserve(raw_postings.size());
    for (const auto& p : raw_postings) {
        if (!tombstones_->is_deleted(p.doc_id)) {
            live_postings.push_back(p);
        }
    }

    if (live_postings.empty()) {
        return {};
    }

    // 3. Extract positive query terms (including phrase terms, excluding NOT terms) for BM25
    std::vector<std::string> clean_terms = parser_->extract_positive_terms(query_str);

    // 4. BM25 scoring & O(N log K) Min-Heap Top-K selection
    auto top_k = ranker_->rank_top_k(clean_terms, live_postings, k);

    // 5. Assemble search results with file metadata and snippets
    std::vector<SearchResult> results;
    results.reserve(top_k.size());

    for (const auto& scored : top_k) {
        SearchResult res;
        res.doc_id = scored.doc_id;
        res.score = scored.score;
        res.path = reader_->get_document_path(scored.doc_id);
        res.snippet = extract_snippet(res.path, scored.doc_id, clean_terms);
        for (const auto& t : clean_terms) {
            if (reader_->is_code_definition(scored.doc_id, t)) {
                res.is_definition = true;
                break;
            }
        }
        results.push_back(std::move(res));
    }

    return results;
}

std::vector<std::string> SearchEngine::autocomplete(const std::string& prefix, size_t limit) const {
    return trie_->get_completions(prefix, limit);
}

void SearchEngine::delete_document(doc_id_t doc_id) {
    tombstones_->mark_deleted(doc_id);
    tombstones_->save();
}

uint32_t SearchEngine::total_documents() const {
    uint32_t total = reader_->total_docs();
    uint32_t del = static_cast<uint32_t>(tombstones_->deleted_count());
    return total > del ? (total - del) : 0;
}

uint32_t SearchEngine::deleted_documents() const {
    return static_cast<uint32_t>(tombstones_->deleted_count());
}

double SearchEngine::average_doc_length() const {
    return reader_->average_doc_length();
}

size_t SearchEngine::vocabulary_size() const {
    return trie_->size();
}

std::vector<DocumentRecord> SearchEngine::list_documents() const {
    auto all = reader_->get_all_documents();
    std::vector<DocumentRecord> live;
    live.reserve(all.size());
    for (const auto& d : all) {
        if (!tombstones_->is_deleted(d.id)) {
            live.push_back(d);
        }
    }
    return live;
}

doc_id_t SearchEngine::next_doc_id() const {
    auto all = reader_->get_all_documents();
    doc_id_t max_id = 0;
    if (all.empty()) return 0;
    for (const auto& d : all) {
        if (d.id >= max_id) max_id = d.id + 1;
    }
    return max_id;
}

std::string SearchEngine::extract_snippet(const std::string& filepath,
                                          doc_id_t doc_id,
                                          const std::vector<std::string>& query_terms) const {
    auto to_lower_str = [](const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        return out;
    };

    std::string raw_content;
    std::ifstream file(filepath);
    if (file.is_open()) {
        std::ostringstream ss;
        ss << file.rdbuf();
        raw_content = ss.str();
    } else {
        auto it = inline_contents_.find(doc_id);
        if (it != inline_contents_.end()) {
            raw_content = it->second;
        }
    }

    if (!raw_content.empty()) {
        std::istringstream lines(raw_content);
        std::string line;
        std::string first_match;
        std::string first_def;
        std::string first_nonempty;

        while (std::getline(lines, line)) {
            size_t start = line.find_first_not_of(" \t\r\n");
            if (start == std::string::npos) continue;
            std::string trimmed = line.substr(start);
            if (trimmed.empty()) continue;

            if (first_nonempty.empty() && trimmed.size() > 5) {
                first_nonempty = trimmed;
            }

            std::string lower_line = to_lower_str(trimmed);
            bool matches_query = false;
            for (const auto& term : query_terms) {
                if (!term.empty() && lower_line.find(term) != std::string::npos) {
                    matches_query = true;
                    break;
                }
            }

            bool is_def_line = (trimmed.find("class ") != std::string::npos ||
                                trimmed.find("struct ") != std::string::npos ||
                                trimmed.find("void ") != std::string::npos ||
                                trimmed.find("bool ") != std::string::npos ||
                                trimmed.find("float ") != std::string::npos);

            if (matches_query && is_def_line) {
                if (trimmed.size() > 140) trimmed = trimmed.substr(0, 137) + "...";
                return trimmed;
            }
            if (matches_query && first_match.empty()) {
                first_match = trimmed;
            }
            if (is_def_line && first_def.empty()) {
                first_def = trimmed;
            }
        }

        std::string chosen = !first_match.empty() ? first_match
                           : (!first_def.empty() ? first_def : first_nonempty);
        if (!chosen.empty()) {
            if (chosen.size() > 140) chosen = chosen.substr(0, 137) + "...";
            return chosen;
        }
    }

    return "// Source: " + filepath + " - Indexed C++ module";
}
