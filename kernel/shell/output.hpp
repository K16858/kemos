#pragma once

#include <cstdint>

enum class ErrorKind {
  kFailed,
  kUsage,
  kNotFound,
  kIo,
  kBusy,
  kNoDevice,
  kTimeout,
  kNoMemory,
};

const char* ErrorKindName(ErrorKind kind);

// Command output writer. JSON mode renders the structure calls as one compact
// single-line document; text mode renders only Text(). Structure calls are
// no-ops in text mode and Text() is a no-op in JSON mode. Machine mode renders
// the JSON document to the serial frame and Text() to the console only; id is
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

  bool json() const { return json_; }

  void Text(const char* format, ...);

  void Str(const char* key, const char* value);
  void Uint(const char* key, uint64_t value);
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

  static constexpr int kMaxDepth = 8;

  bool json_;
  bool text_;
  bool machine_ = false;
  int64_t id_ = -1;
  bool opened_ = false;
  int depth_ = 0;
  bool has_item_[kMaxDepth] = {};
};
