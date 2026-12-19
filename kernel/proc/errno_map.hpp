#pragma once

#include "fs/fs_error.hpp"
#include "proc/syscall_numbers.h"

// FsErrorに対応する負のerrno。成功は0
inline int ErrnoFromFs(FsError e) {
  switch (e) {
    case FsError::kOk:
      return 0;
    case FsError::kNotFound:
      return -ENOENT;
    case FsError::kExists:
      return -EEXIST;
    case FsError::kNotDir:
      return -ENOTDIR;
    case FsError::kIsDir:
      return -EISDIR;
    case FsError::kNotEmpty:
      return -ENOTEMPTY;
    case FsError::kBusy:
      return -EBUSY;
    case FsError::kNoSpace:
      return -ENOSPC;
    case FsError::kInvalid:
      return -EINVAL;
    case FsError::kIo:
      return -EIO;
  }
  return -EIO;
}
