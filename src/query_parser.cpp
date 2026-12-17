#include "query/query_parser.hpp"
#include "query/boolean_retriever.hpp"
#include "query/phrase_matcher.hpp"
#include <unordered_set>

QueryParser::QueryParser(IndexReader& reader)
    : reader_(reader), tokenizer_(false) {}

namespace {
std::vector<std::string> split_phrase_words(const std::string& phrase_str) {
    std::string clean = phrase_str;
    if (clean.size() >= 2 && clean.front() == '"' && clean.back() == '"') {
        clean = clean.substr(1, clean.size() - 2);
    }

    std::vector<std::string> words;
    size_t i = 0;
    const size_t n = clean.size();
    while (i < n) {
        while (i < n && !Tokenizer::is_alphanumeric_or_symbol(clean[i])) {
            i++;
        }
        if (i >= n) break;
        size_t start = i;
        while (i < n && Tokenizer::is_alphanumeric_or_symbol(clean[i])) {
            i++;
        }
        std::string norm = Tokenizer::normalize(clean.substr(start, i - start));
        if (!norm.empty()) {
            words.push_back(std::move(norm));
        }
    }
    return words;
}
} // namespace

std::vector<Posting> QueryParser::eval_term(const std::string& term) {
    if (!reader_.has_term(term)) {
        return {};
    }
    return reader_.get_postings(term);
}

std::vector<Posting> QueryParser::eval_phrase(const std::string& phrase_str) {
    std::vector<std::string> words = split_phrase_words(phrase_str);
    if (words.empty()) return {};

    std::vector<std::vector<Posting>> term_postings;
    term_postings.reserve(words.size());
    for (const auto& w : words) {
        if (!reader_.has_term(w)) {
            return {}; // If any phrase word is missing from corpus, phrase match is empty
        }
        term_postings.push_back(reader_.get_postings(w));
    }

    return PhraseMatcher::match_sequence(term_postings);
}

std::vector<Posting> QueryParser::eval_all_docs() const {
    auto ids = reader_.get_all_doc_ids();
    std::vector<Posting> all;
    all.reserve(ids.size());
    for (doc_id_t id : ids) {
        all.emplace_back(id, 1, std::vector<uint32_t>{});
    }
    return all;
}

std::vector<Posting> QueryParser::parse_factor(const std::vector<std::string>& tokens, size_t& pos) {
    if (pos >= tokens.size()) return {};

    const std::string& tok = tokens[pos];
    if (tok == "NOT") {
        pos++;
        auto excluded = parse_factor(tokens, pos);
        return BooleanRetriever::difference(eval_all_docs(), excluded);
    }

    if (tok == "(") {
        pos++;
        auto inner = parse_or(tokens, pos);
        if (pos < tokens.size() && tokens[pos] == ")") {
            pos++;
        }
        return inner;
    }

    if (tok == ")" || tok == "AND" || tok == "OR") {
        return {};
    }

    pos++;
    if (tok.size() >= 2 && tok.front() == '"' && tok.back() == '"') {
        return eval_phrase(tok);
    }
    return eval_term(tok);
}

std::vector<Posting> QueryParser::parse_and(const std::vector<std::string>& tokens, size_t& pos) {
    auto left = parse_factor(tokens, pos);

    while (pos < tokens.size()) {
        const std::string& tok = tokens[pos];
        if (tok == "OR" || tok == ")") {
            break;
        }
        if (tok == "AND") {
            pos++;
            auto right = parse_factor(tokens, pos);
            left = BooleanRetriever::intersect(left, right);
        } else if (tok == "NOT") {
            pos++;
            auto right = parse_factor(tokens, pos);
            left = BooleanRetriever::difference(left, right);
        } else {
            // Implicit AND between adjacent terms/phrases/groups
            auto right = parse_factor(tokens, pos);
            left = BooleanRetriever::intersect(left, right);
        }
    }

    return left;
}

std::vector<Posting> QueryParser::parse_or(const std::vector<std::string>& tokens, size_t& pos) {
    auto left = parse_and(tokens, pos);

    while (pos < tokens.size() && tokens[pos] == "OR") {
        pos++;
        auto right = parse_and(tokens, pos);
        left = BooleanRetriever::merge_union(left, right);
    }

    return left;
}

std::vector<Posting> QueryParser::execute(const std::string& query_str) {
    auto tokens = tokenizer_.tokenize_query(query_str);
    if (tokens.empty()) return {};

    size_t pos = 0;
    return parse_or(tokens, pos);
}

std::vector<std::string> QueryParser::extract_positive_terms(const std::string& query_str) const {
    auto tokens = tokenizer_.tokenize_query(query_str);
    std::vector<std::string> result;
    std::unordered_set<std::string> seen;

    auto add_unique = [&](const std::string& t) {
        if (!t.empty() && seen.insert(t).second) {
            result.push_back(t);
        }
    };

    bool negate_next = false;
    int paren_negate_depth = 0;
    int paren_depth = 0;

    for (const auto& tok : tokens) {
        if (tok == "(") {
            paren_depth++;
            if (negate_next && paren_negate_depth == 0) {
                paren_negate_depth = paren_depth;
                negate_next = false;
            }
            continue;
        }
        if (tok == ")") {
            if (paren_negate_depth == paren_depth) {
                paren_negate_depth = 0;
            }
            if (paren_depth > 0) paren_depth--;
            continue;
        }
        if (tok == "AND" || tok == "OR") {
            negate_next = false;
            continue;
        }
        if (tok == "NOT") {
            negate_next = true;
            continue;
        }

        bool is_negated = negate_next || (paren_negate_depth > 0);
        negate_next = false;
        if (is_negated) continue;

        if (tok.size() >= 2 && tok.front() == '"' && tok.back() == '"') {
            for (const auto& w : split_phrase_words(tok)) {
                add_unique(w);
            }
        } else {
            add_unique(tok);
        }
    }

    return result;
}
