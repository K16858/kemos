#include <cstring>

#include "lib/json.hpp"
#include "shell/command.hpp"

namespace {

constexpr size_t kArenaSize = 16384;
uint8_t g_storage[kArenaSize];

// path == nullptr: the document must be rejected. Otherwise it must parse and
// the string or number text at `path` must equal `expect`; expect == nullptr
// requires the path to be absent.
struct Case {
  const char* name;
  const char* json;
  const char* path;
  const char* expect;
};

const Case kCases[] = {
    {"object", "{\"a\":1,\"b\":[true,false,null]}", "a", "1"},
    {"array index", "[\"x\",\"y\",\"z\"]", "2", "z"},
    {"api shape",
     "{\"content\":[{\"type\":\"text\",\"text\":\"hi\"}],\"usage\":{\"input_tokens\":7}}",
     "content.0.text", "hi"},
    {"nested count", "{\"usage\":{\"input_tokens\":7}}", "usage.input_tokens", "7"},
    {"missing key", "{\"a\":1}", "b", nullptr},
    {"index out of range", "[1]", "1", nullptr},
    {"key on array", "[1]", "a", nullptr},
    {"index on object key", "{\"0\":\"v\"}", "0", "v"},
    {"unicode bmp", "{\"s\":\"\\u00e9\\u3042\"}", "s", "\xc3\xa9\xe3\x81\x82"},
    {"surrogate pair", "{\"s\":\"\\ud83d\\ude00\"}", "s", "\xf0\x9f\x98\x80"},
    {"raw utf8", "{\"s\":\"\xe3\x81\x82\"}", "s", "\xe3\x81\x82"},
    {"whitespace", " \t\r\n{ \"a\" : [ 1 , 2 ] }\n ", "a.1", "2"},
    {"neg and exp", "[-0,-12,1.5e3,2E-2]", "2", "1.5e3"},
    {"int64 min", "[-9223372036854775808]", "0", "-9223372036854775808"},
    {"int64 overflow keeps text", "[9223372036854775808]", "0", "9223372036854775808"},
    {"duplicate key first", "{\"a\":\"1\",\"a\":\"2\"}", "a", "1"},

    {"empty", "", nullptr, nullptr},
    {"only space", "  ", nullptr, nullptr},
    {"trailing comma array", "[1,]", nullptr, nullptr},
    {"trailing comma object", "{\"a\":1,}", nullptr, nullptr},
    {"missing colon", "{\"a\" 1}", nullptr, nullptr},
    {"unquoted key", "{a:1}", nullptr, nullptr},
    {"single quotes", "{'a':1}", nullptr, nullptr},
    {"leading zero", "[01]", nullptr, nullptr},
    {"bare minus", "[-]", nullptr, nullptr},
    {"dot without digits", "[1.]", nullptr, nullptr},
    {"exp without digits", "[1e]", nullptr, nullptr},
    {"plus sign", "[+1]", nullptr, nullptr},
    {"bad literal", "[tru]", nullptr, nullptr},
    {"truncated literal", "nul", nullptr, nullptr},
    {"unterminated string", "\"abc", nullptr, nullptr},
    {"dangling backslash", "\"abc\\", nullptr, nullptr},
    {"bad escape", "\"\\x\"", nullptr, nullptr},
    {"short \\u", "\"\\u12\"", nullptr, nullptr},
    {"non-hex \\u", "\"\\u12G4\"", nullptr, nullptr},
    {"lone high surrogate", "\"\\ud83d\"", nullptr, nullptr},
    {"lone low surrogate", "\"\\ude00\"", nullptr, nullptr},
    {"high then non-low", "\"\\ud83d\\u0041\"", nullptr, nullptr},
    {"control char", "\"a\tb\"", nullptr, nullptr},
    {"unclosed array", "[1,2", nullptr, nullptr},
    {"unclosed object", "{\"a\":1", nullptr, nullptr},
    {"mismatched brackets", "[1}", nullptr, nullptr},
    {"trailing garbage", "{} x", nullptr, nullptr},
    {"two documents", "1 2", nullptr, nullptr},
    {"depth 17", "[[[[[[[[[[[[[[[[[]]]]]]]]]]]]]]]]]", nullptr, nullptr},
};

bool RunCase(const Case& c, const char** why) {
  JsonArena arena = {g_storage, kArenaSize, 0};
  JsonError error;
  const JsonValue* doc = JsonParse(c.json, strlen(c.json), arena, error);
  if (c.path == nullptr) {
    *why = "accepted invalid input";
    return doc == nullptr && error.message != nullptr;
  }
  if (doc == nullptr) {
    *why = "parse failed";
    return false;
  }
  *why = "lookup mismatch";
  const JsonValue* v = JsonGet(doc, c.path);
  if (c.expect == nullptr) {
    return v == nullptr;
  }
  return v != nullptr && v->str != nullptr && strcmp(v->str, c.expect) == 0;
}

const JsonValue* Parse(const char* text, size_t len, JsonArena& arena) {
  JsonError error;
  return JsonParse(text, len, arena, error);
}

struct Check {
  const char* name;
  bool (*run)();
};

template <size_t N>
const JsonValue* ParseLiteral(const char (&text)[N], JsonArena& arena) {
  return Parse(text, N - 1, arena);
}

const Check kChecks[] = {
    {"escape decoding with NUL",
     [] {
       JsonArena arena = {g_storage, kArenaSize, 0};
       const JsonValue* v =
           ParseLiteral("\"a\\n\\t\\\"\\\\\\/b\\u0000c\"", arena);
       return v != nullptr && v->len == 9 &&
              memcmp(v->str, "a\n\t\"\\/b\0c", 10) == 0;
     }},
    {"integer values",
     [] {
       JsonArena arena = {g_storage, kArenaSize, 0};
       const JsonValue* v = ParseLiteral("[-42,1.0,9223372036854775808]", arena);
       int64_t n = 0;
       return v != nullptr && JsonInteger(JsonGet(v, "0"), &n) && n == -42 &&
              !JsonInteger(JsonGet(v, "1"), &n) &&
              !JsonInteger(JsonGet(v, "2"), &n);
     }},
    {"bool and null",
     [] {
       JsonArena arena = {g_storage, kArenaSize, 0};
       const JsonValue* v = ParseLiteral("[true,false,null]", arena);
       const JsonValue* t = JsonGet(v, "0");
       const JsonValue* f = JsonGet(v, "1");
       const JsonValue* z = JsonGet(v, "2");
       return t != nullptr && f != nullptr && z != nullptr &&
              t->type == JsonType::kBool && t->boolean &&
              f->type == JsonType::kBool && !f->boolean &&
              z->type == JsonType::kNull;
     }},
    {"empty containers",
     [] {
       JsonArena arena = {g_storage, kArenaSize, 0};
       const JsonValue* v = ParseLiteral("{\"a\":{},\"b\":[]}", arena);
       const JsonValue* a = JsonGet(v, "a");
       const JsonValue* b = JsonGet(v, "b");
       return a != nullptr && b != nullptr && a->type == JsonType::kObject &&
              b->type == JsonType::kArray && a->count == 0 && b->count == 0;
     }},
    {"depth 16 accepted",
     [] {
       JsonArena arena = {g_storage, kArenaSize, 0};
       return ParseLiteral("[[[[[[[[[[[[[[[[]]]]]]]]]]]]]]]]", arena) != nullptr;
     }},
    {"arena exhaustion",
     [] {
       JsonArena arena = {g_storage, 64, 0};
       JsonError error;
       return JsonParse("[1,2,3,4,5,6,7,8,9]", 19, arena, error) == nullptr &&
              error.message != nullptr;
     }},
    {"error offset",
     [] {
       JsonArena arena = {g_storage, kArenaSize, 0};
       JsonError error;
       return JsonParse("[1,x]", 5, arena, error) == nullptr && error.offset == 3;
     }},
    {"quote escaping",
     [] {
       char out[32];
       size_t pos = 0;
       return JsonQuote("a\"\\\n\x01\xc3\xa9", out, sizeof(out), &pos) &&
              pos == 17 && memcmp(out, "\"a\\\"\\\\\\n\\u0001\xc3\xa9\"", 17) == 0;
     }},
    {"quote overflow",
     [] {
       char out[4];
       size_t pos = 0;
       return !JsonQuote("abc", out, sizeof(out), &pos) && pos == 0;
     }},
    {"length bounds the input",
     [] {
       JsonArena arena = {g_storage, kArenaSize, 0};
       return Parse("[1] garbage", 3, arena) != nullptr;
     }},
};

Status CmdJsontest(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  unsigned passed = 0;
  unsigned failed = 0;
  out.BeginArray("failures");
  for (const Case& c : kCases) {
    const char* why = nullptr;
    if (RunCase(c, &why)) {
      ++passed;
    } else {
      ++failed;
      out.Text("FAIL %s: %s\n", c.name, why);
      out.BeginObject();
      out.Str("name", c.name);
      out.Str("why", why);
      out.EndObject();
    }
  }
  for (const Check& c : kChecks) {
    if (c.run()) {
      ++passed;
    } else {
      ++failed;
      out.Text("FAIL %s\n", c.name);
      out.BeginObject();
      out.Str("name", c.name);
      out.Str("why", "check failed");
      out.EndObject();
    }
  }
  out.EndArray();
  out.Text("json: %u passed, %u failed\n", passed, failed);
  out.Uint("passed", passed);
  out.Uint("failed", failed);
  return Ok();
}

const Command kCommands[] = {
    {"jsontest", "run the JSON parser self-tests", "jsontest", CmdJsontest},
};

}  // namespace

const CommandTable kJsonCommands = {kCommands,
                                    sizeof(kCommands) / sizeof(kCommands[0])};
