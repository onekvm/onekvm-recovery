// SPDX-License-Identifier: MIT
#include "recovery-tls.h"

#include <openssl/bn.h>
#include <openssl/ec.h>

SSL_CTX *recovery_tls_context(void)
{
	SSL_CTX *ctx = NULL;
	EVP_PKEY *key = EVP_EC_gen("P-256");
	X509 *cert = X509_new();
	BIGNUM *serial = BN_new();
	X509_NAME *name;

	if (!key || !cert || !serial)
		goto out;

	/* The high bit keeps the positive serial 128 bits long. */
	if (BN_rand(serial, 128, BN_RAND_TOP_ONE, BN_RAND_BOTTOM_ANY) != 1 ||
	    !BN_to_ASN1_INTEGER(serial, X509_get_serialNumber(cert)) ||
	    X509_set_version(cert, 2) != 1 || X509_set_pubkey(cert, key) != 1)
		goto out;

	/* Recovery can start before the device clock is set. */
	if (ASN1_TIME_set_string_X509(X509_getm_notBefore(cert), "19700101000000Z") != 1 ||
	    ASN1_TIME_set_string_X509(X509_getm_notAfter(cert), "99991231235959Z") != 1)
		goto out;

	name = X509_get_subject_name(cert);
	if (!name || X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
	    (const unsigned char *)"OneKVM Recovery", -1, -1, 0) != 1 ||
	    X509_set_issuer_name(cert, name) != 1 || X509_sign(cert, key, EVP_sha256()) <= 0)
		goto out;

	ctx = SSL_CTX_new(TLS_server_method());
	if (ctx && (SSL_CTX_use_certificate(ctx, cert) != 1 || SSL_CTX_use_PrivateKey(ctx, key) != 1)) {
		SSL_CTX_free(ctx);
		ctx = NULL;
	}

out:
	BN_free(serial);
	X509_free(cert);
	EVP_PKEY_free(key);
	return ctx;
}
