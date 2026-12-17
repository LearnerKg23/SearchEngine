#include "engine.hpp"
#include <iostream>
#include <string>
#include <vector>

#define TEST_ASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "\033[1;31m[FAIL] " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\033[0m\n"; \
            return false; \
        } \
    } while (0)

bool test_end_to_end_engine_fixes() {
    std::string dir = "bin/.test_engine_e2e";
    {
        SearchEngine engine(dir);
        engine.add_document(0, "src/http_server.cpp", 1000,
            "class HttpServer { void parseHttpRequest server(); };");
        engine.add_document(1, "docs/notes.md", 1001,
            "The server mentions parseHttpRequest in comments and text.");
        engine.add_document(2, "src/cache.cpp", 1002,
            "storage engine without database dependency.");
        TEST_ASSERT(engine.commit(), "Initial commit failed");
    }

    // Reopen, test camelCase phrase, BM25 definition boost, incremental add, and tombstone
    SearchEngine engine(dir);
    TEST_ASSERT(engine.load(), "Load failed");
    TEST_ASSERT(engine.total_documents() == 3, "Expected 3 documents");

    // 1. Phrase search with camelCase identifier followed by word
    auto phrase_hits = engine.search("\"parseHttpRequest server\"", 10);
    TEST_ASSERT(phrase_hits.size() == 1 && phrase_hits[0].doc_id == 0,
                "CamelCase phrase query '\"parseHttpRequest server\"' failed");

    // 2. Definition boost: Doc 0 defines HttpServer, Doc 1 mentions parseHttpRequest
    auto def_hits = engine.search("httpserver", 10);
    TEST_ASSERT(!def_hits.empty() && def_hits[0].doc_id == 0 && def_hits[0].is_definition,
                "Definition flag/boost failed");

    // 3. Incremental add after load() must preserve prior 3 documents
    engine.add_document(3, "src/new_file.cpp", 1003,
        "void newFeature() { return; }");
    TEST_ASSERT(engine.commit(), "Incremental commit failed");
    TEST_ASSERT(engine.total_documents() == 4, "Incremental commit must preserve earlier documents");

    auto old_hits = engine.search("storage NOT database", 10);
    TEST_ASSERT(old_hits.size() == 1 && old_hits[0].doc_id == 2 && old_hits[0].score > 0.0f,
                "Prior doc lost or zero score on NOT query after incremental commit");

    // 4. Autocomplete + snippet verification
    auto ac = engine.autocomplete("par", 5);
    TEST_ASSERT(!ac.empty(), "Autocomplete failed");
    TEST_ASSERT(phrase_hits[0].snippet.find("parseHttpRequest") != std::string::npos,
                "Snippet should include matching query line");

    // 5. Soft deletion via tombstone
    engine.delete_document(2);
    auto after_del = engine.search("storage NOT database", 10);
    TEST_ASSERT(after_del.empty(), "Soft-deleted doc should be excluded");
    TEST_ASSERT(engine.total_documents() == 3, "Live document count should decrement after tombstone");

    std::cout << "\033[1;32m[PASS]\033[0m test_end_to_end_engine_fixes\n";
    return true;
}

int main() {
    std::cout << "\n=== Running End-to-End SearchEngine Regression Tests ===\n";
    if (!test_end_to_end_engine_fixes()) {
        std::cerr << "\n\033[1;31m>>> E2E ENGINE TESTS FAILED! <<<\033[0m\n\n";
        return 1;
    }
    std::cout << "\n\033[1;32m>>> ALL E2E ENGINE TESTS PASSED! <<<\033[0m\n\n";
    return 0;
}
