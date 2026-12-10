// SPDX-License-Identifier: MIT
#ifndef RECOVERY_TLS_H
#define RECOVERY_TLS_H

#include <openssl/ssl.h>

SSL_CTX *recovery_tls_context(void);

#endif
