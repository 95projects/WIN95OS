#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Test-PKI: zwei Ketten (Google-artig ECDSA, Amazon-artig RSA) + eine mit RSA-4096
set -e
cd "$(dirname "$0")"; rm -rf pki; mkdir pki; cd pki
ext() { printf "basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n"; }
# --- Google-artig: ECDSA P-384 Root -> ECDSA P-256 Zwischen -> ECDSA P-256 Blatt
openssl ecparam -name secp384r1 -genkey -noout -out g_root.key
openssl req -x509 -new -key g_root.key -sha384 -days 3650 -subj "/C=US/O=Test Trust Services LLC/CN=Test GTS Root R4" -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" -out g_root.pem
openssl ecparam -name prime256v1 -genkey -noout -out g_int.key
openssl req -new -key g_int.key -subj "/C=US/O=Test Trust Services/CN=Test WE2" -out g_int.csr
ext > ext_ca.cnf; echo "pathlen" >/dev/null
openssl x509 -req -in g_int.csr -CA g_root.pem -CAkey g_root.key -CAcreateserial -sha384 -days 1800 -extfile ext_ca.cnf -out g_int.pem
openssl ecparam -name prime256v1 -genkey -noout -out g_leaf.key
openssl req -new -key g_leaf.key -subj "/CN=*.google.test" -out g_leaf.csr
printf "basicConstraints=CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName=DNS:*.google.test,DNS:google.test,DNS:www.google.test\n" > ext_leaf_g.cnf
openssl x509 -req -in g_leaf.csr -CA g_int.pem -CAkey g_int.key -CAcreateserial -sha256 -days 90 -extfile ext_leaf_g.cnf -out g_leaf.pem
cat g_leaf.pem g_int.pem > g_chain.pem
# --- Amazon-artig: RSA-2048 Root -> RSA-2048 Zwischen -> RSA-2048 Blatt, viele SANs
openssl genrsa -out a_root.key 2048 2>/dev/null
openssl req -x509 -new -key a_root.key -sha256 -days 3650 -subj "/C=US/O=Test/CN=Test Amazon Root CA 1" -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" -out a_root.pem
openssl genrsa -out a_int.key 2048 2>/dev/null
openssl req -new -key a_int.key -subj "/C=US/O=Test/CN=Test RSA 2048 M02" -out a_int.csr
openssl x509 -req -in a_int.csr -CA a_root.pem -CAkey a_root.key -CAcreateserial -sha256 -days 1800 -extfile ext_ca.cnf -out a_int.pem
openssl genrsa -out a_leaf.key 2048 2>/dev/null
openssl req -new -key a_leaf.key -subj "/CN=amazon.test" -out a_leaf.csr
SAN="DNS:amazon.test,DNS:www.amazon.test"; for i in $(seq 1 40); do SAN="$SAN,DNS:shop$i.amazon.test"; done
printf "basicConstraints=CA:FALSE\nkeyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\nsubjectAltName=$SAN\n" > ext_leaf_a.cnf
openssl x509 -req -in a_leaf.csr -CA a_int.pem -CAkey a_int.key -CAcreateserial -sha256 -days 365 -extfile ext_leaf_a.cnf -out a_leaf.pem
cat a_leaf.pem a_int.pem > a_chain.pem
# --- RSA-4096-Kette (DigiCert/GlobalSign-artig)
openssl genrsa -out d_root.key 4096 2>/dev/null
openssl req -x509 -new -key d_root.key -sha384 -days 3650 -subj "/C=US/O=Test/CN=Test Global Root 4096" -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" -out d_root.pem
openssl genrsa -out d_int.key 4096 2>/dev/null
openssl req -new -key d_int.key -subj "/C=US/O=Test/CN=Test Global G2 TLS RSA SHA256 2020 CA1" -out d_int.csr
openssl x509 -req -in d_int.csr -CA d_root.pem -CAkey d_root.key -CAcreateserial -sha384 -days 1800 -extfile ext_ca.cnf -out d_int.pem
openssl genrsa -out d_leaf.key 2048 2>/dev/null
openssl req -new -key d_leaf.key -subj "/CN=bank.test" -out d_leaf.csr
printf "basicConstraints=CA:FALSE\nkeyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\nsubjectAltName=DNS:bank.test,DNS:www.bank.test\n" > ext_leaf_d.cnf
openssl x509 -req -in d_leaf.csr -CA d_int.pem -CAkey d_int.key -CAcreateserial -sha384 -days 365 -extfile ext_leaf_d.cnf -out d_leaf.pem
cat d_leaf.pem d_int.pem > d_chain.pem
cat g_root.pem a_root.pem d_root.pem > test_roots.pem
ls
