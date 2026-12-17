#pragma once
#include "common/types.hpp"
#include "index/index_reader.hpp"
#include "tokenizer/tokenizer.hpp"
#include <string>
#include <vector>

class QueryParser {
public:
    explicit QueryParser(IndexReader& reader);

    // Parses and executes a query, returning filtered matching postings
    std::vector<Posting> execute(const std::string& query_str);

    // Extracts normalized positive query terms (including phrase words, excluding negated terms)
    std::vector<std::string> extract_positive_terms(const std::string& query_str) const;

private:
    IndexReader& reader_;
    Tokenizer tokenizer_;

    std::vector<Posting> eval_term(const std::string& term);
    std::vector<Posting> eval_phrase(const std::string& phrase);
    std::vector<Posting> eval_all_docs() const;

    std::vector<Posting> parse_or(const std::vector<std::string>& tokens, size_t& pos);
    std::vector<Posting> parse_and(const std::vector<std::string>& tokens, size_t& pos);
    std::vector<Posting> parse_factor(const std::vector<std::string>& tokens, size_t& pos);
};
