#include "index/index_writer.hpp"
#include "index/index_reader.hpp"
#include <fstream>
#include <iostream>
#include <algorithm>
#include <numeric>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

static bool make_directory(const std::string& path) {
    if (path.empty()) return true;
    std::string current;
    for (size_t i = 0; i < path.size(); ++i) {
        char c = path[i];
        current.push_back(c);
        bool is_sep = (c == '/' || c == '\\');
        if (is_sep || i + 1 == path.size()) {
            // Skip Windows drive root like "D:" or "D:\"
            if (current.size() <= 3 && current.find(':') != std::string::npos) {
                continue;
            }
            std::string dir = is_sep && current.size() > 1 ? current.substr(0, current.size() - 1) : current;
            if (dir.empty()) continue;
#ifdef _WIN32
            if (!CreateDirectoryA(dir.c_str(), NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
                if (i + 1 == path.size()) return false;
            }
#else
            if (mkdir(dir.c_str(), 0755) != 0 && errno != EEXIST) {
                if (i + 1 == path.size()) return false;
            }
#endif
        }
    }
    return true;
}

IndexWriter::IndexWriter(std::string index_dir)
    : index_dir_(std::move(index_dir)) {}

void IndexWriter::clear() {
    doc_table_.clear();
    memory_index_.clear();
    doc_definitions_.clear();
}

void IndexWriter::import_from(IndexReader& reader) {
    clear();
    auto docs = reader.get_all_documents();
    for (const auto& d : docs) {
        doc_table_.push_back({d.id, d.path, d.length, d.timestamp});
        const auto& defs = reader.get_doc_definitions(d.id);
        if (!defs.empty()) {
            doc_definitions_[d.id] = defs;
        }
    }
    auto terms = reader.get_all_terms();
    for (const auto& term : terms) {
        memory_index_[term] = reader.get_postings(term);
    }
}

void IndexWriter::add_document(doc_id_t doc_id, const std::string& path, 
                               uint64_t last_modified, const std::vector<Token>& tokens) {
    uint32_t doc_len = static_cast<uint32_t>(tokens.size());
    doc_table_.push_back({doc_id, path, doc_len, last_modified});

    for (const auto& token : tokens) {
        if (token.text.empty()) continue;

        if (token.is_code_definition) {
            doc_definitions_[doc_id].insert(token.text);
        }

        auto& postings = memory_index_[token.text];
        if (postings.empty() || postings.back().doc_id != doc_id) {
            postings.emplace_back(doc_id);
        }
        Posting& current = postings.back();
        current.term_frequency++;
        current.positions.push_back(token.position);
    }
}

bool IndexWriter::commit() {
    if (!make_directory(index_dir_)) {
        std::cerr << "Failed to create index directory: " << index_dir_ << "\n";
        return false;
    }

    std::string docs_path = index_dir_ + "/docs.bin";
    std::string dict_path = index_dir_ + "/dict.bin";
    std::string postings_path = index_dir_ + "/postings.bin";

    // 1. Serialize docs.bin
    {
        std::ofstream docs_out(docs_path, std::ios::binary);
        if (!docs_out.is_open()) return false;

        uint32_t magic = MAGIC_BYTES;
        uint16_t version = FORMAT_VERSION;
        uint32_t count = static_cast<uint32_t>(doc_table_.size());

        uint64_t total_words = 0;
        for (const auto& d : doc_table_) {
            total_words += d.length;
        }
        double avg_dl = (count > 0) ? (static_cast<double>(total_words) / count) : 0.0;

        docs_out.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        docs_out.write(reinterpret_cast<const char*>(&version), sizeof(version));
        docs_out.write(reinterpret_cast<const char*>(&count), sizeof(count));
        docs_out.write(reinterpret_cast<const char*>(&avg_dl), sizeof(avg_dl));

        for (const auto& doc : doc_table_) {
            docs_out.write(reinterpret_cast<const char*>(&doc.id), sizeof(doc.id));
            docs_out.write(reinterpret_cast<const char*>(&doc.length), sizeof(doc.length));
            docs_out.write(reinterpret_cast<const char*>(&doc.timestamp), sizeof(doc.timestamp));

            uint16_t path_len = static_cast<uint16_t>(doc.path.size());
            docs_out.write(reinterpret_cast<const char*>(&path_len), sizeof(path_len));
            docs_out.write(doc.path.data(), path_len);
        }
    }

    // 2. Serialize postings.bin and dict.bin simultaneously
    {
        std::ofstream postings_out(postings_path, std::ios::binary);
        std::ofstream dict_out(dict_path, std::ios::binary);
        if (!postings_out.is_open() || !dict_out.is_open()) return false;

        uint32_t magic = MAGIC_BYTES;
        uint16_t version = FORMAT_VERSION;
        uint32_t term_count = static_cast<uint32_t>(memory_index_.size());

        dict_out.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        dict_out.write(reinterpret_cast<const char*>(&version), sizeof(version));
        dict_out.write(reinterpret_cast<const char*>(&term_count), sizeof(term_count));

        for (auto& pair : memory_index_) {
            const std::string& term = pair.first;
            std::vector<Posting>& postings = pair.second;

            // Maintain strictly ascending doc_id invariant
            std::sort(postings.begin(), postings.end(), [](const Posting& a, const Posting& b) {
                return a.doc_id < b.doc_id;
            });

            uint64_t offset = static_cast<uint64_t>(postings_out.tellp());

            // Write postings payload to postings.bin
            for (const auto& p : postings) {
                postings_out.write(reinterpret_cast<const char*>(&p.doc_id), sizeof(p.doc_id));
                postings_out.write(reinterpret_cast<const char*>(&p.term_frequency), sizeof(p.term_frequency));

                uint32_t pos_count = static_cast<uint32_t>(p.positions.size());
                postings_out.write(reinterpret_cast<const char*>(&pos_count), sizeof(pos_count));
                if (pos_count > 0) {
                    postings_out.write(reinterpret_cast<const char*>(p.positions.data()), 
                                       pos_count * sizeof(uint32_t));
                }
            }

            uint64_t end_offset = static_cast<uint64_t>(postings_out.tellp());
            uint32_t byte_len = static_cast<uint32_t>(end_offset - offset);

            // Write term metadata to dict.bin
            uint16_t term_len = static_cast<uint16_t>(term.size());
            uint32_t doc_freq = static_cast<uint32_t>(postings.size());

            dict_out.write(reinterpret_cast<const char*>(&term_len), sizeof(term_len));
            dict_out.write(term.data(), term_len);
            dict_out.write(reinterpret_cast<const char*>(&doc_freq), sizeof(doc_freq));
            dict_out.write(reinterpret_cast<const char*>(&offset), sizeof(offset));
            dict_out.write(reinterpret_cast<const char*>(&byte_len), sizeof(byte_len));
        }
    }

    // 3. Serialize optional code-definition metadata (defs.bin)
    {
        std::string defs_path = index_dir_ + "/defs.bin";
        std::ofstream defs_out(defs_path, std::ios::binary);
        if (!defs_out.is_open()) return false;

        uint32_t magic = MAGIC_BYTES;
        uint16_t version = FORMAT_VERSION;
        uint32_t doc_def_count = static_cast<uint32_t>(doc_definitions_.size());

        defs_out.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        defs_out.write(reinterpret_cast<const char*>(&version), sizeof(version));
        defs_out.write(reinterpret_cast<const char*>(&doc_def_count), sizeof(doc_def_count));

        for (const auto& pair : doc_definitions_) {
            doc_id_t id = pair.first;
            uint32_t term_cnt = static_cast<uint32_t>(pair.second.size());
            defs_out.write(reinterpret_cast<const char*>(&id), sizeof(id));
            defs_out.write(reinterpret_cast<const char*>(&term_cnt), sizeof(term_cnt));
            for (const auto& t : pair.second) {
                uint16_t tlen = static_cast<uint16_t>(t.size());
                defs_out.write(reinterpret_cast<const char*>(&tlen), sizeof(tlen));
                defs_out.write(t.data(), tlen);
            }
        }
    }

    return true;
}
