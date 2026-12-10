// SPDX-License-Identifier: MIT
#include "../src/recovery-tls.h"

#include <openssl/bn.h>
#include <openssl/err.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
	if (!(condition)) { \
		fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #condition); \
		ERR_print_errors_fp(stderr); \
		exit(EXIT_FAILURE); \
	} \
} while (0)

static void check_certificate(SSL_CTX *ctx)
{
	X509 *cert = SSL_CTX_get0_certificate(ctx);
	EVP_PKEY *key = SSL_CTX_get0_privatekey(ctx);
	X509_NAME *subject;
	BIGNUM *serial;
	ASN1_TIME *boundary = ASN1_TIME_new();
	char group[32], cn[32];

	CHECK(cert && key && boundary);
	CHECK(EVP_PKEY_is_a(key, "EC") == 1);
	CHECK(EVP_PKEY_get_group_name(key, group, sizeof(group), NULL) == 1);
	CHECK(OBJ_txt2nid(group) == NID_X9_62_prime256v1);
	CHECK(X509_check_private_key(cert, key) == 1);
	CHECK(X509_verify(cert, X509_get0_pubkey(cert)) == 1);
	CHECK(X509_get_version(cert) == 2);
	CHECK(X509_get_signature_nid(cert) == NID_ecdsa_with_SHA256);
	subject = X509_get_subject_name(cert);
	CHECK(X509_NAME_cmp(subject, X509_get_issuer_name(cert)) == 0);
	CHECK(X509_NAME_get_text_by_NID(subject, NID_commonName, cn, sizeof(cn)) > 0);
	CHECK(strcmp(cn, "OneKVM Recovery") == 0);

	serial = ASN1_INTEGER_to_BN(X509_get0_serialNumber(cert), NULL);
	CHECK(serial && !BN_is_negative(serial) && BN_num_bits(serial) >= 64);
	BN_free(serial);

	CHECK(ASN1_TIME_set_string_X509(boundary, "19700101000000Z") == 1);
	CHECK(ASN1_TIME_compare(X509_get0_notBefore(cert), boundary) == 0);
	CHECK(ASN1_STRING_type(X509_get0_notBefore(cert)) == V_ASN1_UTCTIME);
	CHECK(ASN1_TIME_set_string_X509(boundary, "99991231235959Z") == 1);
	CHECK(ASN1_TIME_compare(X509_get0_notAfter(cert), boundary) == 0);
	CHECK(ASN1_STRING_type(X509_get0_notAfter(cert)) == V_ASN1_GENERALIZEDTIME);
	ASN1_TIME_free(boundary);
}

static void handshake_step(SSL *ssl)
{
	if (!SSL_is_init_finished(ssl)) {
		int result = SSL_do_handshake(ssl);
		if (result != 1) {
			int error = SSL_get_error(ssl, result);
			CHECK(error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE);
		}
	}
}

static void check_handshake(SSL_CTX *server_ctx)
{
	X509 *cert = SSL_CTX_get0_certificate(server_ctx);
	SSL_CTX *client_ctx = SSL_CTX_new(TLS_client_method());
	SSL *client, *server;
	BIO *client_bio, *server_bio;
	X509 *peer;

	CHECK(client_ctx);
	SSL_CTX_set_verify(client_ctx, SSL_VERIFY_PEER, NULL);
	CHECK(X509_STORE_add_cert(SSL_CTX_get_cert_store(client_ctx), cert) == 1);
	/* Verify the certificate with a client clock just after the Unix epoch. */
	X509_VERIFY_PARAM_set_time(SSL_CTX_get0_param(client_ctx), 1);
	client = SSL_new(client_ctx);
	server = SSL_new(server_ctx);
	CHECK(client && server);
	CHECK(BIO_new_bio_pair(&client_bio, 0, &server_bio, 0) == 1);
	SSL_set_bio(client, client_bio, client_bio);
	SSL_set_bio(server, server_bio, server_bio);
	SSL_set_connect_state(client);
	SSL_set_accept_state(server);

	for (int i = 0; i < 100 && (!SSL_is_init_finished(client) || !SSL_is_init_finished(server)); i++) {
		handshake_step(client);
		handshake_step(server);
	}
	CHECK(SSL_is_init_finished(client) && SSL_is_init_finished(server));
	peer = SSL_get0_peer_certificate(client);
	CHECK(peer && X509_cmp(peer, cert) == 0);

	SSL_free(client);
	SSL_free(server);
	SSL_CTX_free(client_ctx);
}

int main(void)
{
	SSL_CTX *first = recovery_tls_context();
	SSL_CTX *second = recovery_tls_context();

	CHECK(first && second);
	check_certificate(first);
	check_certificate(second);
	CHECK(EVP_PKEY_eq(SSL_CTX_get0_privatekey(first), SSL_CTX_get0_privatekey(second)) == 0);
	CHECK(ASN1_INTEGER_cmp(X509_get0_serialNumber(SSL_CTX_get0_certificate(first)),
	                       X509_get0_serialNumber(SSL_CTX_get0_certificate(second))) != 0);
	check_handshake(first);
	SSL_CTX_free(first);
	SSL_CTX_free(second);
	puts("Recovery TLS certificate and in-memory handshake passed");
	return 0;
}
