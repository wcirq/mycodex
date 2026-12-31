#include <workbench/gateway.hpp>

#include <QCoreApplication>

namespace {
void check(bool condition, const char *message) { if (!condition) { fprintf(stderr, "%s\n", message); exit(1); } }
QByteArray event(const QByteArray &json) { return "data: " + json + "\n\n"; }
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);

    wb::Provider anthropic{{}, "Anthropic", "anthropic", "https://example.test/v1", "claude-test", {}};
    wb::ModelStream a(anthropic);
    QByteArray anthropicFrames;
    anthropicFrames += event(R"({"type":"message_start","message":{"usage":{"input_tokens":8}}})");
    anthropicFrames += event(R"({"type":"content_block_start","index":0,"content_block":{"type":"text","text":""}})");
    anthropicFrames += event(R"({"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"正在查看"}})");
    anthropicFrames += event(R"({"type":"content_block_start","index":1,"content_block":{"type":"tool_use","id":"read-1","name":"read_file","input":{}}})");
    anthropicFrames += event(R"({"type":"content_block_delta","index":1,"delta":{"type":"input_json_delta","partial_json":"{\"path\":\"hello.txt\"}"}})");
    anthropicFrames += event(R"({"type":"message_delta","usage":{"output_tokens":3}})");
    check(a.append(anthropicFrames.left(13)).isEmpty(), "incomplete SSE line waits");
    check(a.append(anthropicFrames.mid(13)).contains("正在查看"), "Anthropic text delta");
    const auto aResult = a.finish();
    check(aResult.error.isEmpty() && aResult.content == "正在查看", "Anthropic stream content");
    check(aResult.calls.size() == 1 && aResult.calls.first().name == "read_file"
              && aResult.calls.first().args.value("path") == "hello.txt", "Anthropic streamed tool arguments");
    check(aResult.usageKnown && aResult.inputTokens == 8 && aResult.outputTokens == 3, "Anthropic streamed usage");

    wb::Provider ollama{{}, "Ollama", "ollama", "http://127.0.0.1:11434", "local", {}};
    wb::ModelStream o(ollama);
    QByteArray ollamaFrames;
    ollamaFrames += R"({"message":{"content":"检查"},"done":false})" "\n";
    ollamaFrames += R"({"message":{"content":"完成","tool_calls":[{"function":{"name":"read_file","arguments":{"path":"hello.txt"}}}]},"done":false})" "\n";
    ollamaFrames += R"({"done":true,"prompt_eval_count":5,"eval_count":2})" "\n";
    check(o.append(ollamaFrames.left(5)).isEmpty(), "incomplete NDJSON line waits");
    check(o.append(ollamaFrames.mid(5)) == "检查完成", "Ollama text delta");
    const auto oResult = o.finish();
    check(oResult.error.isEmpty() && oResult.content == "检查完成", "Ollama stream content");
    check(oResult.calls.size() == 1 && oResult.calls.first().name == "read_file"
              && oResult.calls.first().args.value("path") == "hello.txt", "Ollama streamed tool arguments");
    check(oResult.usageKnown && oResult.inputTokens == 5 && oResult.outputTokens == 2, "Ollama streamed usage");
    return 0;
}
