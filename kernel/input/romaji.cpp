#include "input/romaji.hpp"

#include <cstring>

#include "shell/printk.hpp"

namespace {

struct Rule {
  const char* romaji;
  const char* kana;
};

constexpr Rule kRules[] = {
    {"a", "あ"}, {"i", "い"}, {"u", "う"}, {"e", "え"}, {"o", "お"},
    {"ka", "か"}, {"ki", "き"}, {"ku", "く"}, {"ke", "け"}, {"ko", "こ"},
    {"ga", "が"}, {"gi", "ぎ"}, {"gu", "ぐ"}, {"ge", "げ"}, {"go", "ご"},
    {"sa", "さ"}, {"si", "し"}, {"su", "す"}, {"se", "せ"}, {"so", "そ"},
    {"za", "ざ"}, {"zi", "じ"}, {"zu", "ず"}, {"ze", "ぜ"}, {"zo", "ぞ"},
    {"ta", "た"}, {"ti", "ち"}, {"tu", "つ"}, {"te", "て"}, {"to", "と"},
    {"da", "だ"}, {"di", "ぢ"}, {"du", "づ"}, {"de", "で"}, {"do", "ど"},
    {"na", "な"}, {"ni", "に"}, {"nu", "ぬ"}, {"ne", "ね"}, {"no", "の"},
    {"ha", "は"}, {"hi", "ひ"}, {"hu", "ふ"}, {"he", "へ"}, {"ho", "ほ"},
    {"ba", "ば"}, {"bi", "び"}, {"bu", "ぶ"}, {"be", "べ"}, {"bo", "ぼ"},
    {"pa", "ぱ"}, {"pi", "ぴ"}, {"pu", "ぷ"}, {"pe", "ぺ"}, {"po", "ぽ"},
    {"ma", "ま"}, {"mi", "み"}, {"mu", "む"}, {"me", "め"}, {"mo", "も"},
    {"ya", "や"}, {"yu", "ゆ"}, {"ye", "いぇ"}, {"yo", "よ"}, {"ra", "ら"},
    {"ri", "り"}, {"ru", "る"}, {"re", "れ"}, {"ro", "ろ"}, {"wa", "わ"},
    {"wi", "うぃ"}, {"we", "うぇ"}, {"wo", "を"}, {"fa", "ふぁ"},
    {"fi", "ふぃ"}, {"fu", "ふ"}, {"fe", "ふぇ"}, {"fo", "ふぉ"},
    {"va", "ゔぁ"}, {"vi", "ゔぃ"}, {"vu", "ゔ"}, {"ve", "ゔぇ"},
    {"vo", "ゔぉ"}, {"ja", "じゃ"}, {"ji", "じ"}, {"ju", "じゅ"},
    {"je", "じぇ"}, {"jo", "じょ"}, {"kya", "きゃ"}, {"kyi", "きぃ"},
    {"kyu", "きゅ"}, {"kye", "きぇ"}, {"kyo", "きょ"}, {"gya", "ぎゃ"},
    {"gyi", "ぎぃ"}, {"gyu", "ぎゅ"}, {"gye", "ぎぇ"}, {"gyo", "ぎょ"},
    {"sya", "しゃ"}, {"syi", "しぃ"}, {"syu", "しゅ"}, {"sye", "しぇ"},
    {"syo", "しょ"}, {"zya", "じゃ"}, {"zyi", "じぃ"}, {"zyu", "じゅ"},
    {"zye", "じぇ"}, {"zyo", "じょ"}, {"jya", "じゃ"}, {"jyi", "じぃ"},
    {"jyu", "じゅ"}, {"jye", "じぇ"}, {"jyo", "じょ"}, {"tya", "ちゃ"},
    {"tyi", "ちぃ"}, {"tyu", "ちゅ"}, {"tye", "ちぇ"}, {"tyo", "ちょ"},
    {"cya", "ちゃ"}, {"cyi", "ちぃ"}, {"cyu", "ちゅ"}, {"cye", "ちぇ"},
    {"cyo", "ちょ"}, {"dya", "ぢゃ"}, {"dyi", "ぢぃ"}, {"dyu", "ぢゅ"},
    {"dye", "ぢぇ"}, {"dyo", "ぢょ"}, {"nya", "にゃ"}, {"nyi", "にぃ"},
    {"nyu", "にゅ"}, {"nye", "にぇ"}, {"nyo", "にょ"}, {"hya", "ひゃ"},
    {"hyi", "ひぃ"}, {"hyu", "ひゅ"}, {"hye", "ひぇ"}, {"hyo", "ひょ"},
    {"bya", "びゃ"}, {"byi", "びぃ"}, {"byu", "びゅ"}, {"bye", "びぇ"},
    {"byo", "びょ"}, {"pya", "ぴゃ"}, {"pyi", "ぴぃ"}, {"pyu", "ぴゅ"},
    {"pye", "ぴぇ"}, {"pyo", "ぴょ"}, {"mya", "みゃ"}, {"myi", "みぃ"},
    {"myu", "みゅ"}, {"mye", "みぇ"}, {"myo", "みょ"}, {"rya", "りゃ"},
    {"ryi", "りぃ"}, {"ryu", "りゅ"}, {"rye", "りぇ"}, {"ryo", "りょ"},
    {"fya", "ふゃ"}, {"fyi", "ふぃ"}, {"fyu", "ふゅ"}, {"fye", "ふぇ"},
    {"fyo", "ふょ"}, {"sha", "しゃ"}, {"shi", "し"}, {"shu", "しゅ"},
    {"she", "しぇ"}, {"sho", "しょ"}, {"cha", "ちゃ"}, {"chi", "ち"},
    {"chu", "ちゅ"}, {"che", "ちぇ"}, {"cho", "ちょ"}, {"tsa", "つぁ"},
    {"tsi", "つぃ"}, {"tsu", "つ"}, {"tse", "つぇ"}, {"tso", "つぉ"},
    {"thi", "てぃ"}, {"thu", "てゅ"}, {"dhi", "でぃ"}, {"dhu", "でゅ"},
    {"xa", "ぁ"}, {"xi", "ぃ"}, {"xu", "ぅ"}, {"xe", "ぇ"}, {"xo", "ぉ"},
    {"xya", "ゃ"}, {"xyu", "ゅ"}, {"xyo", "ょ"}, {"xtu", "っ"}, {"xtsu", "っ"},
    {"xwa", "ゎ"}, {"la", "ぁ"}, {"li", "ぃ"}, {"lu", "ぅ"}, {"le", "ぇ"},
    {"lo", "ぉ"}, {"lya", "ゃ"}, {"lyu", "ゅ"}, {"lyo", "ょ"}, {"ltu", "っ"},
    {"ltsu", "っ"}, {"lwa", "ゎ"}, {"nn", "ん"}, {"n'", "ん"}, {"xn", "ん"},
    {"-", "ー"}, {",", "、"}, {".", "。"}, {"[", "「"}, {"]", "」"},
};

const char* Find(const char* romaji) {
  for (const Rule& rule : kRules) {
    if (strcmp(rule.romaji, romaji) == 0) {
      return rule.kana;
    }
  }
  return nullptr;
}

bool IsPrefix(const char* romaji) {
  const size_t n = strlen(romaji);
  for (const Rule& rule : kRules) {
    if (strncmp(rule.romaji, romaji, n) == 0) {
      return true;
    }
  }
  return false;
}

void Append(char (&kana)[Romaji::kKanaMax], const char* s) {
  const size_t n = strlen(kana);
  snprintk(kana + n, sizeof(kana) - n, "%s", s);
}

}  // namespace

// Adds `c` to the pending letters if a rule still matches them.
bool Romaji::Extend(char c, char (&kana)[kKanaMax]) {
  const size_t n = strlen(pending_);
  char next[sizeof(pending_) + 1];
  memcpy(next, pending_, n);
  next[n] = c;
  next[n + 1] = '\0';
  if (const char* found = Find(next)) {
    Append(kana, found);
    Clear();
    return true;
  }
  if (!IsPrefix(next)) {
    return false;
  }
  memcpy(pending_, next, n + 2);
  return true;
}

bool Romaji::Feed(char c, char (&kana)[kKanaMax]) {
  kana[0] = '\0';
  if (Extend(c, kana)) {
    return true;
  }
  const bool consonant = c >= 'a' && c <= 'z' && strchr("aiueon", c) == nullptr;
  if (consonant && pending_[1] == '\0' &&
      (pending_[0] == c || (pending_[0] == 't' && c == 'c'))) {
    Append(kana, "っ");
    pending_[0] = c;
    return true;
  }
  Flush(kana);
  return Extend(c, kana);
}

void Romaji::Flush(char (&kana)[kKanaMax]) {
  if (strcmp(pending_, "n") == 0) {
    Append(kana, "ん");
  }
  Clear();
}

void Romaji::Backspace() {
  const size_t n = strlen(pending_);
  if (n > 0) {
    pending_[n - 1] = '\0';
  }
}
