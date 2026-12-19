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

void Output::Quote(const char* s) {
  Write("\"");
  for (; *s != '\0'; ++s) {
    const unsigned char c = static_cast<unsigned char>(*s);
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
  Write("\"");
}

void Output::Str(const char* key, const char* value) {
  if (!json_) {
    return;
  }
  Item(key);
  Quote(value);
}

void Output::Uint(const char* key, uint64_t value) {
  if (!json_) {
    return;
  }
  Item(key);
  char buf[24];
  snprintk(buf, sizeof(buf), "%lu", static_cast<unsigned long long>(value));
  Write(buf);
}

void Output::Hex(const char* key, uint64_t value) {
  if (!json_) {
    return;
  }
  Item(key);
  char buf[24];
  snprintk(buf, sizeof(buf), "\"0x%lx\"", static_cast<unsigned long long>(value));
  Write(buf);
}

void Output::Bool(const char* key, bool value) {
  if (!json_) {
    return;
  }
  Item(key);
  Write(value ? "true" : "false");
}

void Output::BeginObject(const char* key) {
  if (!json_) {
    return;
  }
  Item(key);
  Write("{");
  has_item_[++depth_] = false;
}

void Output::EndObject() {
  if (!json_) {
    return;
  }
  Write("}");
  --depth_;
}

void Output::BeginArray(const char* key) {
  if (!json_) {
    return;
  }
  Item(key);
  Write("[");
  has_item_[++depth_] = false;
}

void Output::EndArray() {
  if (!json_) {
    return;
  }
  Write("]");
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
    Text("%s\n", message);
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
