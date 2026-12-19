#include "shell/output.hpp"

#include <cstdarg>

#include "shell/printk.hpp"

void Output::Text(const char* format, ...) {
  if (json_) {
    return;
  }
  va_list args;
  va_start(args, format);
  vprintk(format, args);
  va_end(args);
}

void Output::Open() {
  if (opened_) {
    return;
  }
  opened_ = true;
  has_item_[0] = true;
  printk("{\"ok\":true");
}

void Output::Item(const char* key) {
  Open();
  if (has_item_[depth_]) {
    printk(",");
  }
  has_item_[depth_] = true;
  if (key != nullptr) {
    Quote(key);
    printk(":");
  }
}

void Output::Quote(const char* s) {
  printk("\"");
  for (; *s != '\0'; ++s) {
    const unsigned char c = static_cast<unsigned char>(*s);
    switch (c) {
      case '"':
        printk("\\\"");
        break;
      case '\\':
        printk("\\\\");
        break;
      case '\n':
        printk("\\n");
        break;
      case '\r':
        printk("\\r");
        break;
      case '\t':
        printk("\\t");
        break;
      default:
        if (c < 0x20) {
          printk("\\u%04x", static_cast<unsigned>(c));
        } else {
          printk("%c", c);
        }
        break;
    }
  }
  printk("\"");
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
  printk("%lu", static_cast<unsigned long long>(value));
}

void Output::Hex(const char* key, uint64_t value) {
  if (!json_) {
    return;
  }
  Item(key);
  printk("\"0x%lx\"", static_cast<unsigned long long>(value));
}

void Output::Bool(const char* key, bool value) {
  if (!json_) {
    return;
  }
  Item(key);
  printk(value ? "true" : "false");
}

void Output::BeginObject(const char* key) {
  if (!json_) {
    return;
  }
  Item(key);
  printk("{");
  has_item_[++depth_] = false;
}

void Output::EndObject() {
  if (!json_) {
    return;
  }
  printk("}");
  --depth_;
}

void Output::BeginArray(const char* key) {
  if (!json_) {
    return;
  }
  Item(key);
  printk("[");
  has_item_[++depth_] = false;
}

void Output::EndArray() {
  if (!json_) {
    return;
  }
  printk("]");
  --depth_;
}

void Output::Finish() {
  if (!json_) {
    return;
  }
  Open();
  printk("}\n");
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
  if (!json_) {
    printk("%s\n", message);
    return;
  }
  printk("{\"ok\":false,\"error\":");
  Quote(message);
  printk(",\"code\":\"%s\"}\n", ErrorKindName(kind));
}
