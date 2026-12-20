#include "shell/output.hpp"

#include <cstdarg>

#include "shell/machine.hpp"
#include "shell/printk.hpp"

void Output::Text(const char* format, ...) {
  if (!text_) {
    return;
  }
  va_list args;
  va_start(args, format);
  if (machine_) {
    vprintk_console(format, args);
  } else {
    vprintk(format, args);
  }
  va_end(args);
}

void Output::Write(const char* s) {
  if (machine_) {
    MachineWrite(s);
  } else {
    printk("%s", s);
  }
}

void Output::Header(bool ok) {
  char buf[48];
  if (machine_) {
    if (id_ < 0) {
      snprintk(buf, sizeof(buf), "{\"id\":null,\"ok\":%s", ok ? "true" : "false");
    } else {
      snprintk(buf, sizeof(buf), "{\"id\":%lu,\"ok\":%s",
               static_cast<unsigned long long>(id_), ok ? "true" : "false");
    }
  } else {
    snprintk(buf, sizeof(buf), "{\"ok\":%s", ok ? "true" : "false");
  }
  Write(buf);
}

void Output::Open() {
  if (opened_) {
    return;
  }
  opened_ = true;
  has_item_[0] = true;
  Header(true);
}

void Output::Item(const char* key) {
  Open();
  if (has_item_[depth_]) {
    Write(",");
  }
  has_item_[depth_] = true;
  if (key != nullptr) {
    Quote(key);
    Write(":");
  }
}

void Output::QuoteBody(const char* s, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    char buf[8];
    switch (c) {
      case '"':
        Write("\\\"");
        break;
      case '\\':
        Write("\\\\");
        break;
      case '\n':
        Write("\\n");
        break;
      case '\r':
        Write("\\r");
        break;
      case '\t':
        Write("\\t");
        break;
      default:
        if (c < 0x20) {
          snprintk(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
        } else {
          buf[0] = static_cast<char>(c);
          buf[1] = '\0';
        }
        Write(buf);
        break;
    }
  }
}

void Output::Quote(const char* s) {
  size_t len = 0;
  while (s[len] != '\0') {
    ++len;
  }
  Write("\"");
  QuoteBody(s, len);
  Write("\"");
}

void Output::TextPut(const char* s) {
  if (machine_) {
    printk_console("%s", s);
  } else {
    printk("%s", s);
  }
}

void Output::TextIndent(int width) {
  for (int i = 0; i < width; ++i) {
    TextPut(" ");
  }
}

void Output::TextItem(const char* key) {
  if (is_array_[depth_]) {
    TextIndent(indent_[depth_]);
  } else if (is_inline_[depth_]) {
    if (line_open_) {
      TextPut(" ");
    } else {
      TextIndent(indent_[depth_]);
      line_open_ = true;
    }
    TextPut(key);
    TextPut("=");
  } else {
    TextIndent(indent_[depth_]);
    TextPut(key);
    TextPut(": ");
  }
}

void Output::TextEndItem() {
  if (!is_inline_[depth_]) {
    TextPut("\n");
  }
}

void Output::TextBegin(const char* key, bool array) {
  const int child = depth_ + 1;
  is_array_[child] = array;
  is_inline_[child] = false;
  if (is_array_[depth_]) {
    indent_[child] = indent_[depth_];
    is_inline_[child] = !array;
    return;
  }
  if (is_inline_[depth_] && line_open_) {
    TextPut("\n");
    line_open_ = false;
  }
  const int header = indent_[depth_] + (is_inline_[depth_] ? 2 : 0);
  TextIndent(header);
  TextPut(key);
  TextPut(":\n");
  indent_[child] = header + 2;
}

void Output::TextEnd() {
  if (is_inline_[depth_] && line_open_) {
    TextPut("\n");
    line_open_ = false;
  }
}

void Output::Str(const char* key, const char* value) {
  if (json_) {
    Item(key);
    Quote(value);
  }
  if (text_) {
    TextItem(key);
    TextPut(value);
    TextEndItem();
  }
}

void Output::BeginStr(const char* key) {
  if (json_) {
    Item(key);
    Write("\"");
  }
  raw_last_ = '\n';
}

void Output::StrChunk(const char* data, size_t len) {
  if (json_) {
    QuoteBody(data, len);
  }
  if (!text_ || len == 0) {
    return;
  }
  raw_last_ = data[len - 1];
  char buf[64];
  for (size_t i = 0; i < len;) {
    size_t n = 0;
    while (n + 1 < sizeof(buf) && i < len) {
      buf[n++] = data[i++];
    }
    buf[n] = '\0';
    TextPut(buf);
  }
}

void Output::EndStr() {
  if (json_) {
    Write("\"");
  }
  if (text_ && raw_last_ != '\n') {
    TextPut("\n");
  }
}

void Output::Uint(const char* key, uint64_t value) {
  char buf[24];
  snprintk(buf, sizeof(buf), "%lu", static_cast<unsigned long long>(value));
  if (json_) {
    Item(key);
    Write(buf);
  }
  if (text_) {
    TextItem(key);
    TextPut(buf);
    TextEndItem();
  }
}

void Output::Hex(const char* key, uint64_t value) {
  char buf[24];
  snprintk(buf, sizeof(buf), "0x%lx", static_cast<unsigned long long>(value));
  if (json_) {
    Item(key);
    Write("\"");
    Write(buf);
    Write("\"");
  }
  if (text_) {
    TextItem(key);
    TextPut(buf);
    TextEndItem();
  }
}

void Output::Bool(const char* key, bool value) {
  const char* text = value ? "true" : "false";
  if (json_) {
    Item(key);
    Write(text);
  }
  if (text_) {
    TextItem(key);
    TextPut(text);
    TextEndItem();
  }
}

void Output::BeginObject(const char* key) {
  if (json_) {
    Item(key);
    Write("{");
    has_item_[depth_ + 1] = false;
  }
  if (text_) {
    TextBegin(key, false);
  }
  ++depth_;
}

void Output::EndObject() {
  if (text_) {
    TextEnd();
  }
  if (json_) {
    Write("}");
  }
  --depth_;
}

void Output::BeginArray(const char* key) {
  if (json_) {
    Item(key);
    Write("[");
    has_item_[depth_ + 1] = false;
  }
  if (text_) {
    TextBegin(key, true);
  }
  ++depth_;
}

void Output::EndArray() {
  if (json_) {
    Write("]");
  }
  --depth_;
}

void Output::Finish() {
  if (!json_) {
    return;
  }
  Open();
  Write("}\n");
}

const char* ErrorKindName(ErrorKind kind) {
  switch (kind) {
    case ErrorKind::kUsage:
      return "usage";
    case ErrorKind::kNotFound:
      return "not_found";
    case ErrorKind::kIo:
      return "io";
    case ErrorKind::kBusy:
      return "busy";
    case ErrorKind::kNoDevice:
      return "no_device";
    case ErrorKind::kTimeout:
      return "timeout";
    case ErrorKind::kNoMemory:
      return "no_memory";
    case ErrorKind::kFailed:
      break;
  }
  return "failed";
}

void Output::Error(const char* message, ErrorKind kind) {
  if (text_) {
    TextPut(message);
    TextPut("\n");
  }
  if (!json_) {
    return;
  }
  Header(false);
  Write(",\"error\":");
  Quote(message);
  Write(",\"code\":\"");
  Write(ErrorKindName(kind));
  Write("\"}\n");
}
