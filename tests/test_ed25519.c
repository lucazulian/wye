// SHA-512 and Ed25519 (base/sha512.h, base/ed25519.h) against the published vectors.
#include "test.h"
#include "base/arena.h"
#include "base/ed25519.h"
#include "base/sha512.h"

#include <stdio.h>
#include <string.h>

static void unhex(const char *hex, u8 *out, usize len) {
    for (usize i = 0; i < len; i++) {
        unsigned byte = 0;
        sscanf(hex + 2 * i, "%2x", &byte);
        out[i] = (u8)byte;
    }
}

static Str hex_of(Arena *arena, const u8 *bytes, usize len) {
    char *out = arena_alloc_n(arena, char, len * 2 + 1);
    for (usize i = 0; i < len; i++) snprintf(out + 2 * i, 3, "%02x", bytes[i]);
    return (Str){out, len * 2};
}

static Str sha512_of_a(Arena *arena, usize count, usize piece) {
    Sha512 s;
    u8 digest[64];
    char run[1024];
    memset(run, 'a', sizeof run);
    sha512_init(&s);
    for (usize done = 0; done < count;) {
        usize n = MIN(piece, count - done);
        sha512_update(&s, run, n);
        done += n;
    }
    sha512_final(&s, digest);
    return hex_of(arena, digest, 64);
}

// The digests of runs of the letter a, as Python's hashlib gives them: the lengths around
// where the padding takes a second block.
TEST(sha512_digests_of_known_inputs) {
    ArenaMark scratch = scratch_begin(NULL);
    static const struct {
        usize count;
        const char *hex;
    } k_cases[] = {
        {0, "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce"
            "47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e"},
        {3, "d6f644b19812e97b5d871658d6d3400ecd4787faeb9b8990c1e7608288664be7"
            "7257104a58d033bcf1a0e0945ff06468ebe53e2dff36e248424c7273117dac09"},
        {111, "fa9121c7b32b9e01733d034cfc78cbf67f926c7ed83e82200ef8681819692176"
              "0b4beff48404df811b953828274461673c68d04e297b0eb7b2b4d60fc6b566a2"},
        {112, "c01d080efd492776a1c43bd23dd99d0a2e626d481e16782e75d54c2503b5dc32"
              "bd05f0f1ba33e568b88fd2d970929b719ecbb152f58f130a407c8830604b70ca"},
        {127, "828613968b501dc00a97e08c73b118aa8876c26b8aac93df128502ab360f91ba"
              "b50a51e088769a5c1eff4782ace147dce3642554199876374291f5d921629502"},
        {128, "b73d1929aa615934e61a871596b3f3b33359f42b8175602e89f7e06e5f658a24"
              "3667807ed300314b95cacdd579f3e33abdfbe351909519a846d465c59582f321"},
        {129, "4f681e0bd53cda4b5a2041cc8a06f2eabde44fb16c951fbd5b87702f07aeab61"
              "1565b19c47fde30587177ebb852e3971bbd8d3fd30da18d71037dfbd98420429"},
        {1000, "67ba5535a46e3f86dbfbed8cbbaf0125c76ed549ff8b0b9e03e0c88cf90fa634"
               "fa7b12b47d77b694de488ace8d9a65967dc96df599727d3292a8d9d447709c97"},
        {1000000, "e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973eb"
                  "de0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b"},
    };
    for (usize i = 0; i < ARRAY_LEN(k_cases); i++) {
        CHECK_STR(sha512_of_a(scratch.arena, k_cases[i].count, 1024),
                  str_from_cstr(k_cases[i].hex));
        // The same whatever the pieces it arrives in.
        CHECK_STR(sha512_of_a(scratch.arena, k_cases[i].count, 7), str_from_cstr(k_cases[i].hex));
    }
    // FIPS 180-4's own example.
    Sha512 s;
    u8 digest[64];
    sha512_init(&s);
    sha512_update(&s, "abc", 3);
    sha512_final(&s, digest);
    CHECK_STR(hex_of(scratch.arena, digest, 64),
              S("ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
                "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"));
    scratch_end(scratch);
}

// RFC 8032, section 7.1: TEST 1, TEST 2, TEST 3 and TEST SHA(abc).
static const struct {
    const char *seed, *public_key, *message, *signature;
} k_rfc8032[] = {
    {"9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
     "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
     "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
     "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"},
    {"4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
     "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
     "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
     "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"},
    {"c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
     "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
     "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
     "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"},
    {"833fe62409237b9d62ec77587520911e9a759cec1d19755b7da901b96dca3d42",
     "ec172b93ad5e563bf4932c70e1245034c35467ef2efd4d64ebf819683467e2bf",
     "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
     "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
     "dc2a4459e7369633a52b1bf277839a00201009a3efbf3ecb69bea2186c26b589"
     "09351fc9ac90b3ecfdfbc7c66431e0303dca179c138ac17ad9bef1177331a704"},
};

TEST(ed25519_rfc8032_vectors) {
    ArenaMark scratch = scratch_begin(NULL);
    for (usize i = 0; i < ARRAY_LEN(k_rfc8032); i++) {
        u8 seed[32], want_key[32], want_signature[64], message[64], key[32], signature[64];
        usize len = strlen(k_rfc8032[i].message) / 2;
        unhex(k_rfc8032[i].seed, seed, 32);
        unhex(k_rfc8032[i].public_key, want_key, 32);
        unhex(k_rfc8032[i].signature, want_signature, 64);
        unhex(k_rfc8032[i].message, message, len);
        Str text = {(const char *)message, len};

        ed25519_public(seed, key);
        CHECK_STR(hex_of(scratch.arena, key, 32), str_from_cstr(k_rfc8032[i].public_key));
        ed25519_sign(seed, text, signature);
        CHECK_STR(hex_of(scratch.arena, signature, 64), str_from_cstr(k_rfc8032[i].signature));
        CHECK(ed25519_verify(want_key, text, want_signature));
    }
    scratch_end(scratch);
}

// A message longer than a block of the hash, as the RFC's 1023-byte test is: the signature is
// what a reference written from the RFC's formulas gives for TEST 1's key.
TEST(ed25519_signs_a_long_message) {
    ArenaMark scratch = scratch_begin(NULL);
    u8 seed[32], key[32], signature[64], message[1023];
    unhex(k_rfc8032[0].seed, seed, 32);
    for (usize i = 0; i < sizeof message; i++) message[i] = (u8)(i * 7);
    Str text = {(const char *)message, sizeof message};
    ed25519_public(seed, key);
    ed25519_sign(seed, text, signature);
    CHECK_STR(hex_of(scratch.arena, signature, 64),
              S("9e92bd1165524ca077ca428540a69eb402be8dedb0b7ef746aaebcd6d76aa26b"
                "c53d3cdd39a2903ce6530198ab64d8c94e098e69282f83439edec0c0a2a2e801"));
    CHECK(ed25519_verify(key, text, signature));
    scratch_end(scratch);
}

TEST(ed25519_refuses_what_was_not_signed) {
    u8 seed[32], key[32], other[32], signature[64];
    unhex(k_rfc8032[2].seed, seed, 32);
    unhex(k_rfc8032[2].public_key, key, 32);
    unhex(k_rfc8032[1].public_key, other, 32);
    Str message = S("{\"serial\": 4, \"extensions\": []}");
    ed25519_sign(seed, message, signature);
    CHECK(ed25519_verify(key, message, signature));

    // Another message, a shorter one, an empty one.
    CHECK(!ed25519_verify(key, S("{\"serial\": 5, \"extensions\": []}"), signature));
    CHECK(!ed25519_verify(key, str_sub(message, 0, message.len - 1), signature));
    CHECK(!ed25519_verify(key, S(""), signature));
    // Another key.
    CHECK(!ed25519_verify(other, message, signature));
    // A bit of every byte of the signature and of the key: a different one in each, so that
    // every position in a byte is tried.
    for (usize i = 0; i < 64; i++) {
        u8 changed[64];
        memcpy(changed, signature, 64);
        changed[i] ^= (u8)(1u << (i % 8));
        CHECK(!ed25519_verify(key, message, changed));
    }
    for (usize i = 0; i < 32; i++) {
        u8 changed[32];
        memcpy(changed, key, 32);
        changed[i] ^= (u8)(1u << (i % 8));
        CHECK(!ed25519_verify(changed, message, signature));
    }
}

// The order of the group, least significant byte first.
static const u8 k_order[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                               0xa2, 0xde, 0xf9, 0xde, 0x14, 0,    0,    0,    0,    0,    0,
                               0,    0,    0,    0,    0,    0,    0,    0,    0,    0x10};

// S + order is the same number modulo the order, so it would pass the equation: a second
// signature of the same message, made by anyone. It is refused.
TEST(ed25519_refuses_a_signature_that_is_not_reduced) {
    u8 key[32], signature[64], message[2];
    unhex(k_rfc8032[2].public_key, key, 32);
    unhex(k_rfc8032[2].signature, signature, 64);
    unhex(k_rfc8032[2].message, message, 2);
    Str text = {(const char *)message, 2};
    CHECK(ed25519_verify(key, text, signature));
    u32 carry = 0;
    for (int i = 0; i < 32; i++) {
        u32 sum = signature[32 + i] + k_order[i] + carry;
        signature[32 + i] = (u8)sum;
        carry = sum >> 8;
    }
    CHECK_EQ(carry, 0);
    CHECK(!ed25519_verify(key, text, signature));

    // The order itself, which is zero, and the number just below it, which is reduced: only
    // the second reaches the equation, and fails it.
    memcpy(signature + 32, k_order, 32);
    CHECK(!ed25519_verify(key, text, signature));
    signature[32]--;
    CHECK(!ed25519_verify(key, text, signature));
}

TEST(ed25519_refuses_keys_that_are_not_points) {
    u8 signature[64] = {0}, key[32];
    signature[0] = 1; // R = the neutral point, S = 0: what the neutral key would accept
    // y = 2 is on no point of the curve.
    memset(key, 0, 32);
    key[0] = 2;
    CHECK(!ed25519_verify(key, S("x"), signature));
    // y = p + 1 names the point of y = 1 a second time.
    memset(key, 0xff, 32);
    key[0] = 0xee;
    key[31] = 0x7f;
    CHECK(!ed25519_verify(key, S("x"), signature));
    // x = 0 written with the sign of an odd x.
    memset(key, 0, 32);
    key[0] = 1;
    key[31] = 0x80;
    CHECK(!ed25519_verify(key, S("x"), signature));
    // The neutral point itself is a point, and signs nothing worth having: with it every
    // message passes with this signature, which is why a registry's key is never taken from
    // what the registry sends.
    key[31] = 0;
    CHECK(ed25519_verify(key, S("x"), signature));
}

// The two points of x = 0 are (0, 1) and (0, -1); the second is written with y = p - 1, whose
// top byte is 0x7f. Its sign bit is clear, so it is a key: twice it is the neutral point, and
// the neutral signature passes for the messages whose challenge is even.
TEST(ed25519_reads_the_key_of_order_two) {
    u8 signature[64] = {0}, key[32];
    signature[0] = 1;
    memset(key, 0xff, 32);
    key[0] = 0xec;
    key[31] = 0x7f;
    int passed = 0;
    for (char c = 'a'; c < 'a' + 16; c++) passed += ed25519_verify(key, (Str){&c, 1}, signature);
    CHECK(passed > 0);
    CHECK(passed < 16);
}

// The neutral key takes its challenge out of the equation: S*B must be R. So the bounds of S
// can be met exactly: order - 1 is reduced and gives -B, the order itself is not.
TEST(ed25519_reduced_ends_just_below_the_order) {
    u8 key[32] = {1}, signature[64];
    // -B: the base point's bytes with the sign of x set.
    memset(signature, 0x66, 32);
    signature[0] = 0x58;
    signature[31] = 0xe6;
    memcpy(signature + 32, k_order, 32);
    signature[32]--;
    CHECK(ed25519_verify(key, S("x"), signature));
    // order * B is the neutral point, which is what S = 0 gives: the equation would hold.
    memset(signature, 0, 64);
    signature[0] = 1;
    CHECK(ed25519_verify(key, S("x"), signature));
    memcpy(signature + 32, k_order, 32);
    CHECK(!ed25519_verify(key, S("x"), signature));
}
