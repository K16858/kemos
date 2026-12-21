#pragma once

enum class FsError {
  kOk,
  kNotFound,
  kExists,
  kNotDir,
  kIsDir,
  kNotEmpty,
  kBusy,
  kNoSpace,
  kInvalid,
  kIo,
  kDenied,
  kCrossDevice,
};

inline const char* FsErrorMessage(FsError e) {
  switch (e) {
    case FsError::kOk:
      return "ok";
    case FsError::kNotFound:
      return "not found";
    case FsError::kExists:
      return "already exists";
    case FsError::kNotDir:
      return "not a directory";
    case FsError::kIsDir:
      return "is a directory";
    case FsError::kNotEmpty:
      return "directory not empty";
    case FsError::kBusy:
      return "busy";
    case FsError::kNoSpace:
      return "no space left";
    case FsError::kInvalid:
      return "invalid argument";
    case FsError::kIo:
      return "i/o error";
    case FsError::kDenied:
      return "permission denied";
    case FsError::kCrossDevice:
      return "cannot move between volumes";
  }
  return "error";
}
