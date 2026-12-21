#pragma once

#include <cstddef>
#include <cstdint>

constexpr char32_t kReplacementChar = 0xfffd;

// 1〜4バイトで書き込み、バイト数を返す
size_t Utf8Encode(char32_t cp, char* out);
// s の先頭の1文字を読み、使ったバイト数(1以上)を返す。不正なバイト列は U+FFFD として1バイト進む
size_t Utf8Decode(const char* s, size_t len, char32_t* cp);

// バイト単位で流し込む復号器。1バイトから最大2文字が出る
class Utf8Decoder {
 public:
  int Feed(uint8_t byte, char32_t out[2]);

 private:
  char32_t cp_ = 0;
  char32_t min_ = 0;
  int need_ = 0;
};
