#pragma once

// Turns romaji typed one letter at a time into hiragana.
class Romaji {
 public:
  static constexpr int kKanaMax = 16;

  // Writes the kana completed by `c` to `kana` (may be ""). Returns false if
  // `c` cannot be part of any romaji; it is then left to the caller.
  bool Feed(char c, char (&kana)[kKanaMax]);
  // Ends the input: a lone "n" becomes ん, other unfinished letters are dropped.
  void Flush(char (&kana)[kKanaMax]);
  void Clear() { pending_[0] = '\0'; }
  void Backspace();
  const char* Pending() const { return pending_; }

 private:
  bool Extend(char c, char (&kana)[kKanaMax]);

  char pending_[5] = {};
};
