#pragma once

#include <cstddef>
#include <cstdint>

#include "lib/timezone.hpp"

enum class ErrorKind {
  kFailed,
  kUsage,
  kNotFound,
  kIo,
  kBusy,
  kNoDevice,
  kTimeout,
  kNoMemory,
  kRefused,
};

const char* ErrorKindName(ErrorKind kind);

// Command output writer. Commands describe their result with the structure
// calls only. JSON mode renders them as one compact single-line document; text
// mode renders them as indented lines (see TextItem). Machine mode renders the
// JSON document to the serial frame and the text to the console only; id is
// the request id (negative = unknown) echoed in the document.
class Output {
 public:
  explicit Output(bool json) : json_(json), text_(!json) {}
  static Output Machine(int64_t id) {
    Output out(true);
    out.text_ = true;
    out.machine_ = true;
    out.id_ = id;
    return out;
  }
  // JSON only, written to buf instead of the console. Output that does not
  // fit is dropped and overflowed() becomes true.
  static Output Capture(char* buf, size_t cap) {
    Output out(true);
    out.text_ = false;
    out.capture_ = buf;
    out.capture_cap_ = cap;
    return out;
  }

  // Text only, handed to sink(ctx, text) instead of the console (for
  // redirection). Errors still go to the console.
  static Output Sink(void (*sink)(void* ctx, const char* text), void* ctx) {
    Output out(false);
    out.sink_ = sink;
    out.sink_ctx_ = ctx;
    return out;
  }

  bool json() const { return json_; }
  size_t captured() const { return capture_len_; }
  bool overflowed() const { return overflowed_; }

  void Str(const char* key, const char* value);
  // A string written in chunks. Text mode writes the bytes raw, without key.
  void BeginStr(const char* key);
  void StrChunk(const char* data, size_t len);
  void EndStr();
  void Uint(const char* key, uint64_t value);
  // JSON: raw integer. Text: human readable ("12.3 MiB").
  void Size(const char* key, uint64_t bytes);
  // JSON: unix seconds. Text: local time, "2026-12-20 17:04:05 +09:00" ("-" for 0
  // = unknown).
  void Time(const char* key, uint64_t unix_seconds);
  void Hex(const char* key, uint64_t value);
  void Bool(const char* key, bool value);
  void BeginObject(const char* key = nullptr);
  void EndObject();
  void BeginArray(const char* key);
  void EndArray();

  // Ends the command: closes the JSON document ({"ok":true,...}).
  void Finish();
  // Reports a failure. In JSON mode this must be called before any structure
  // output of the command; in text mode it prints the message.
  void Error(const char* message, ErrorKind kind = ErrorKind::kFailed);

 private:
  void Write(const char* s);
  void Header(bool ok);
  void Open();
  void Item(const char* key);
  void Quote(const char* s);
  void QuoteBody(const char* s, size_t len);
  void TextPut(const char* s);
  void TextIndent(int width);
  void TextItem(const char* key);
  void TextEndItem();
  void TextValue(const char* key, const char* value);
  void TextBegin(const char* key, bool array);
  void TextEnd();

  static constexpr int kMaxDepth = 8;

  bool json_;
  bool text_;
  bool machine_ = false;
  void (*sink_)(void* ctx, const char* text) = nullptr;
  void* sink_ctx_ = nullptr;
  char* capture_ = nullptr;
  size_t capture_cap_ = 0;
  size_t capture_len_ = 0;
  bool overflowed_ = false;
  bool tz_loaded_ = false;
  TimeZone tz_ = {};
  int64_t id_ = -1;
  bool opened_ = false;
  int depth_ = 0;
  bool has_item_[kMaxDepth] = {};
  bool is_array_[kMaxDepth] = {};
  bool is_inline_[kMaxDepth] = {};
  int indent_[kMaxDepth] = {};
  bool line_open_ = false;
  char raw_last_ = '\0';
};
