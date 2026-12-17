#pragma once
#include "common/types.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <cstdint>

class IndexReader;

class IndexWriter {
public:
    explicit IndexWriter(std::string index_dir);

    // Adds a document and its extracted tokens to the accumulation buffer
    void add_document(doc_id_t doc_id, const std::string& path, 
                      uint64_t last_modified, const std::vector<Token>& tokens);

    // Flushes in-memory index to binary files: dict.bin, postings.bin, and docs.bin
    bool commit();

    // Hydrates writer state from an existing opened IndexReader for incremental commits
    void import_from(IndexReader& reader);

    // Discards in-memory accumulation buffer
    void clear();

    size_t pending_documents() const { return doc_table_.size(); }
    size_t unique_terms() const { return memory_index_.size(); }

    static constexpr uint32_t MAGIC_BYTES = 0x53454152; // "SEAR"
    static constexpr uint16_t FORMAT_VERSION = 1;

private:
    std::string index_dir_;

    struct DocEntry {
        doc_id_t id;
        std::string path;
        uint32_t length;
        uint64_t timestamp;
    };

    std::vector<DocEntry> doc_table_;
    // In-memory inverted index: term -> list of postings
    std::unordered_map<std::string, std::vector<Posting>> memory_index_;
    // Code-definition terms per document (doc_id -> set of normalized terms)
    std::unordered_map<doc_id_t, std::unordered_set<std::string>> doc_definitions_;
};
