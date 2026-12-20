#pragma once

#include <cstddef>

extern "C" {
#include <bearssl.h>
}

extern const br_x509_trust_anchor* const kTrustAnchors;
extern const size_t kTrustAnchorCount;
