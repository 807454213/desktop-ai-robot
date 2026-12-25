#include "core/secure.hpp"
#include <mbedtls/sha256.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/ecp.h>
#include <mbedtls/net_sockets.h>

namespace device {
namespace {
constexpr int suites[]={MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,0};
constexpr char label[]="EXPORTER-RobotHost-USB-pairing-v1";
bool fingerprint(const mbedtls_pk_context& key, Pin& out) {
    std::array<uint8_t,192> buf{};
    const int n=mbedtls_pk_write_pubkey_der(&key,buf.data(),buf.size());
    return n>0 && mbedtls_sha256(buf.data()+buf.size()-n,n,out.data(),0)==0;
}
struct Writer {
    mbedtls_x509write_cert v{};
    Writer() { mbedtls_x509write_crt_init(&v); }
    ~Writer() { mbedtls_x509write_crt_free(&v); }
};
int tx(void* p, const unsigned char* src, size_t n) {
    auto& io=*static_cast<Stream*>(p);
    const int r=io.write(io.object,src,n);
    return r>0?r:r==0?MBEDTLS_ERR_SSL_WANT_WRITE:MBEDTLS_ERR_NET_CONN_RESET;
}
int rx(void* p, unsigned char* dst, size_t n) {
    auto& io=*static_cast<Stream*>(p);
    const int r=io.read(io.object,dst,n);
    return r>0?r:r==0?MBEDTLS_ERR_SSL_WANT_READ:MBEDTLS_ERR_NET_CONN_RESET;
}
int result(int rc) {
    if (rc==MBEDTLS_ERR_SSL_WANT_READ || rc==MBEDTLS_ERR_SSL_WANT_WRITE) return 0;
    return rc==0?-1:rc;
}
}
bool Trust::contains(const Pin& p) const { return p!=Pin{} && (p==hosts[0] || p==hosts[1]); }
bool Trust::store(const Pin& p) {
    if (p==Pin{}) return false;
    if (contains(p)) return true;
    for (auto& slot:hosts) if (slot==Pin{}) { slot=p; return true; }
    return false;
}

Identity::Identity() {
    mbedtls_ctr_drbg_init(&random_);
    mbedtls_pk_init(&key_);
    mbedtls_x509_crt_init(&cert_);
}
Identity::~Identity() {
    mbedtls_x509_crt_free(&cert_);
    mbedtls_pk_free(&key_);
    mbedtls_ctr_drbg_free(&random_);
}
bool Identity::init(Entropy entropy, View der) {
    const unsigned char domain[]="RobotDevice-v1";
    if (mbedtls_ctr_drbg_seed(&random_,entropy,nullptr,domain,sizeof(domain)-1)) return false;
    if (der.empty()) {
        if (mbedtls_pk_setup(&key_,mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) ||
            mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1,mbedtls_pk_ec(key_),
                                mbedtls_ctr_drbg_random,&random_)) return false;
    } else if (mbedtls_pk_parse_key(&key_,der.data(),der.size(),nullptr,0,mbedtls_ctr_drbg_random,&random_) ||
               !mbedtls_pk_can_do(&key_,MBEDTLS_PK_ECDSA) || mbedtls_pk_get_bitlen(&key_)!=256) return false;
    Writer w;
    auto* crt=&w.v;
    mbedtls_x509write_crt_set_version(crt,MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(crt,MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(crt,&key_);
    mbedtls_x509write_crt_set_issuer_key(crt,&key_);
    constexpr char name[]="CN=device.robot.invalid";
    uint8_t serial[16];
    if (mbedtls_ctr_drbg_random(&random_,serial,sizeof(serial))) return false;
    serial[0]=(serial[0]&0x7f)|1;
    if (mbedtls_x509write_crt_set_subject_name(crt,name) ||
        mbedtls_x509write_crt_set_issuer_name(crt,name) ||
        mbedtls_x509write_crt_set_serial_raw(crt,serial,sizeof(serial)) ||
        mbedtls_x509write_crt_set_validity(crt,"20240101000000","20491231235959") ||
        mbedtls_x509write_crt_set_basic_constraints(crt,0,-1) ||
        mbedtls_x509write_crt_set_key_usage(crt,MBEDTLS_X509_KU_DIGITAL_SIGNATURE)) return false;
    uint8_t encoded[768];
    const int n=mbedtls_x509write_crt_der(crt,encoded,sizeof(encoded),mbedtls_ctr_drbg_random,&random_);
    return n>0 && !mbedtls_x509_crt_parse_der(&cert_,encoded+sizeof(encoded)-n,n);
}
size_t Identity::save(std::span<uint8_t> der) const {
    int n=mbedtls_pk_write_key_der(&key_,der.data(),der.size());
    if (n<=0) return 0;
    std::memmove(der.data(),der.data()+der.size()-n,n);
    mbedtls_platform_zeroize(der.data()+n,der.size()-n);
    return size_t(n);
}
bool Identity::pin(Pin& out) const { return fingerprint(key_,out); }

Server::Server() { mbedtls_ssl_init(&ssl_); mbedtls_ssl_config_init(&cfg_); }
Server::~Server() { mbedtls_ssl_free(&ssl_); mbedtls_ssl_config_free(&cfg_); }
int Server::verify(void* ctx, mbedtls_x509_crt* cert, int depth, uint32_t* flags) {
    auto& s=*static_cast<Server*>(ctx);
    char subject[64]{};
    constexpr int reject=MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
    if (depth!=0 || !mbedtls_pk_can_do(&cert->pk,MBEDTLS_PK_ECDSA) ||
        mbedtls_pk_get_bitlen(&cert->pk)!=256 ||
        mbedtls_x509_dn_gets(subject,sizeof(subject),&cert->subject)<0 ||
        std::strcmp(subject,"CN=host.robot.invalid") || !fingerprint(cert->pk,s.peer_)) return reject;
    s.provisional_=!s.trust_.contains(s.peer_);
    if (s.provisional_ && !s.unknown_ok_) return reject;
    // Private one-leaf PKI. Prior to TIME after a cold boot the RTC can be in 1970.
    *flags &= ~uint32_t(MBEDTLS_X509_BADCERT_NOT_TRUSTED);
    if (!s.clock_known_) *flags &= ~uint32_t(MBEDTLS_X509_BADCERT_FUTURE);
    s.verified_=*flags==0;
    return s.verified_?0:reject;
}
bool Server::init(Identity& id, const Trust& trust, Link link, bool clock_known, Stream io) {
    if (!io.read || !io.write || link==Link::None || (link==Link::Tcp && !trust.paired())) return false;
    io_=io;
    trust_=trust;
    unknown_ok_=link==Link::Cdc && trust.has_space();
    clock_known_=clock_known;
    if (mbedtls_ssl_config_defaults(&cfg_,MBEDTLS_SSL_IS_SERVER,MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT)) return false;
    mbedtls_ssl_conf_authmode(&cfg_,MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_rng(&cfg_,mbedtls_ctr_drbg_random,&id.random_);
    mbedtls_ssl_conf_min_tls_version(&cfg_,MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&cfg_,MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_ciphersuites(&cfg_,suites);
    mbedtls_ssl_conf_ca_chain(&cfg_,&id.cert_,nullptr);
    mbedtls_ssl_conf_cert_req_ca_list(&cfg_,MBEDTLS_SSL_CERT_REQ_CA_LIST_DISABLED);
    mbedtls_ssl_conf_verify(&cfg_,verify,this);
    if (mbedtls_ssl_conf_own_cert(&cfg_,&id.cert_,&id.key_) || mbedtls_ssl_setup(&ssl_,&cfg_)) return false;
    mbedtls_ssl_set_bio(&ssl_,&io_,tx,rx,nullptr);
    return true;
}
int Server::handshake() {
    if (ready_) return 1;
    int rc=mbedtls_ssl_handshake(&ssl_);
    if (rc) return result(rc);
    if (!verified_ || mbedtls_ssl_get_verify_result(&ssl_) || !mbedtls_ssl_get_peer_cert(&ssl_)) return -1;
    if (provisional_) {
        uint8_t bytes[4]{};
        if (mbedtls_ssl_export_keying_material(&ssl_,bytes,sizeof(bytes),label,sizeof(label)-1,
                                              nullptr,0,0)) return -1;
        code_=u32(bytes)%1000000;
    }
    ready_=true;
    return 1;
}
int Server::read(std::span<uint8_t> dst) {
    return ready_ ? result(mbedtls_ssl_read(&ssl_,dst.data(),dst.size())) : -1;
}
int Server::write(View src) {
    return ready_ ? result(mbedtls_ssl_write(&ssl_,src.data(),src.size())) : -1;
}
}
