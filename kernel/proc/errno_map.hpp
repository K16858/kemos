#pragma once

#include "fs/fs_error.hpp"
#include "net/tcp.hpp"
#include "net/tls.hpp"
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
    case FsError::kDenied:
      return -EACCES;
    case FsError::kCrossDevice:
      return -EXDEV;
  }
  return -EIO;
}

// kTcpErr*/kTlsErr*に対応する負のerrno
inline int ErrnoFromNet(int e) {
  switch (e) {
    case kTcpErrTimeout:
      return -ETIMEDOUT;
    case kTcpErrReset:
      return -ECONNRESET;
    case kTcpErrNoResource:
    case kTlsErrNoMemory:
      return -ENOMEM;
    case kTcpErrClosed:
      return -EPIPE;
    case kTcpErrUnreachable:
      return -EHOSTUNREACH;
    case kTcpErrBadHandle:
      return -EBADF;
    case kTlsErrHandshake:
      return -EPROTO;
    case kTlsErrCertificate:
      return -EACCES;
    default:
      return -EIO;
  }
}

// DnsResolveのエラーメッセージに対応する負のerrno
inline int ErrnoFromDns(const char* message) {
  const auto is = [message](const char* text) {
    const char* a = message;
    while (*a != '\0' && *a == *text) {
      ++a;
      ++text;
    }
    return *a == *text;
  };
  if (is("invalid name")) {
    return -EINVAL;
  }
  if (is("name not found") || is("no A record")) {
    return -ENOENT;
  }
  if (is("no DNS server")) {
    return -ENETUNREACH;
  }
  return -EIO;
}
