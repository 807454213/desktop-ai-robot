#include "protocol/tls.hpp"
#include <windows.h>
#include <bcrypt.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <mbedtls/sha256.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/ecp.h>
#include <algorithm>

namespace robot::wire {
namespace {
int random_bytes(void*,unsigned char* bytes,size_t len) noexcept {
    if(len>ULONG_MAX) return MBEDTLS_ERR_ECP_RANDOM_FAILED;
    return BCryptGenRandom(nullptr,bytes,ULONG(len),BCRYPT_USE_SYSTEM_PREFERRED_RNG)==0
        ?0:MBEDTLS_ERR_ECP_RANDOM_FAILED;
}
void check(int rc) {
    if(rc>=0) return;
    char msg[180]{}; mbedtls_strerror(rc,msg,sizeof(msg)); throw Error(msg);
}
Fingerprint spki(const mbedtls_pk_context& key) {
    std::array<uint8_t,512> der{};
    int n=mbedtls_pk_write_pubkey_der(&key,der.data(),der.size());
    check(n);
    Fingerprint pin{};
    check(mbedtls_sha256(der.data()+der.size()-n,n,pin.data(),0));
    return pin;
}
struct Writer {
    mbedtls_x509write_cert v{};
    Writer(){mbedtls_x509write_crt_init(&v);}
    ~Writer(){mbedtls_x509write_crt_free(&v);}
};
int send_cb(void* ctx,const unsigned char* src,size_t n) noexcept {
    int rc=static_cast<Stream*>(ctx)->write(src,n);
    return rc>0?rc:rc==0?MBEDTLS_ERR_SSL_WANT_WRITE:MBEDTLS_ERR_NET_CONN_RESET;
}
int recv_cb(void* ctx,unsigned char* dst,size_t n) noexcept {
    int rc=static_cast<Stream*>(ctx)->read(dst,n);
    return rc>0?rc:rc==0?MBEDTLS_ERR_SSL_WANT_READ:MBEDTLS_ERR_NET_CONN_RESET;
}
bool pending(int rc) { return rc==MBEDTLS_ERR_SSL_WANT_READ || rc==MBEDTLS_ERR_SSL_WANT_WRITE; }
constexpr int suites[]={MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,0};
}
uint32_t random_nonzero() {
    uint32_t x=0;
    while(!x) check(random_bytes(nullptr,reinterpret_cast<unsigned char*>(&x),sizeof(x)));
    return x;
}
struct Identity::Impl {
    Role role;
    mbedtls_pk_context key{};
    mbedtls_x509_crt cert{};
    explicit Impl(Role r):role(r) {mbedtls_pk_init(&key);mbedtls_x509_crt_init(&cert);}
    ~Impl() {mbedtls_x509_crt_free(&cert);mbedtls_pk_free(&key);}
};
Identity::Identity(Role role,View private_der):impl_(std::make_unique<Impl>(role)) {
    auto* pk=&impl_->key;
    if(private_der.empty()) {
        check(mbedtls_pk_setup(pk,mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)));
        check(mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1,mbedtls_pk_ec(*pk),random_bytes,nullptr));
    } else {
        check(mbedtls_pk_parse_key(pk,private_der.data(),private_der.size(),nullptr,0,random_bytes,nullptr));
        if(!mbedtls_pk_can_do(pk,MBEDTLS_PK_ECDSA) || mbedtls_pk_get_bitlen(pk)!=256)
            throw Error("unexpected identity key");
    }
    Writer crt;
    std::array<uint8_t,16> serial{};
    check(random_bytes(nullptr,serial.data(),serial.size()));
    serial.front()=uint8_t((serial.front()&0x7f)|1);
    const char* name=role==Role::Device?"CN=device.robot.invalid":"CN=host.robot.invalid";
    mbedtls_x509write_crt_set_version(&crt.v,MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt.v,MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt.v,pk);
    mbedtls_x509write_crt_set_issuer_key(&crt.v,pk);
    check(mbedtls_x509write_crt_set_subject_name(&crt.v,name));
    check(mbedtls_x509write_crt_set_issuer_name(&crt.v,name));
    check(mbedtls_x509write_crt_set_serial_raw(&crt.v,serial.data(),serial.size()));
    check(mbedtls_x509write_crt_set_validity(&crt.v,"20240101000000","20491231235959"));
    check(mbedtls_x509write_crt_set_basic_constraints(&crt.v,0,-1));
    check(mbedtls_x509write_crt_set_key_usage(&crt.v,MBEDTLS_X509_KU_DIGITAL_SIGNATURE));
    std::array<uint8_t,1024> der{};
    int n=mbedtls_x509write_crt_der(&crt.v,der.data(),der.size(),random_bytes,nullptr);
    check(n);
    check(mbedtls_x509_crt_parse_der(&impl_->cert,der.data()+der.size()-n,n));
}
Identity::~Identity()=default;
Bytes Identity::private_key() const {
    std::array<uint8_t,512> der{};
    int n=mbedtls_pk_write_key_der(&impl_->key,der.data(),der.size());
    check(n);
    Bytes out(der.end()-n,der.end());
    SecureZeroMemory(der.data(),der.size());
    return out;
}
Fingerprint Identity::fingerprint() const { return spki(impl_->key); }

struct Tls::Impl {
    std::unique_ptr<Stream> io;
    mbedtls_ssl_context ssl{};
    mbedtls_ssl_config conf{};
    Fingerprint expected{},actual{};
    bool pairing=false,verified=false,ready=false;
    explicit Impl(std::unique_ptr<Stream> stream):io(std::move(stream)) {
        mbedtls_ssl_init(&ssl); mbedtls_ssl_config_init(&conf);
    }
    ~Impl() {mbedtls_ssl_free(&ssl);mbedtls_ssl_config_free(&conf);}
    static int verify(void* context,mbedtls_x509_crt* crt,int depth,uint32_t* flags) noexcept {
        auto& self=*static_cast<Impl*>(context);
        // Private one-leaf PKI. Trust the stored public key, never an arbitrary
        // chain. Keep all other checks, including expiry, key usage and hostname.
        if(depth || !mbedtls_pk_can_do(&crt->pk,MBEDTLS_PK_ECDSA)) return MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
        try {
            self.actual=spki(crt->pk);
            if(!self.pairing && self.actual!=self.expected) {
                *flags|=MBEDTLS_X509_BADCERT_OTHER;
                return MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
            }
            *flags&=~uint32_t(MBEDTLS_X509_BADCERT_NOT_TRUSTED);
            self.verified=(*flags==0);
            return 0;
        } catch(...) {return MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;}
    }
};
Tls::Tls(std::unique_ptr<Stream> stream,Identity& id,View pin,bool pair_usb)
    :impl_(std::make_unique<Impl>(std::move(stream))) {
    auto& s=*impl_;
    if(!s.io || (pair_usb && (kind()!=Stream::Kind::Cdc || !pin.empty())) ||
        (!pair_usb && pin.size()!=s.expected.size())) throw Error("trusted TLS identity required");
    s.pairing=pair_usb;
    if(!pair_usb) std::copy(pin.begin(),pin.end(),s.expected.begin());
    bool client=id.impl_->role==Identity::Role::Host;
    auto* cfg=&s.conf;
    check(mbedtls_ssl_config_defaults(cfg,client?MBEDTLS_SSL_IS_CLIENT:MBEDTLS_SSL_IS_SERVER,
                                     MBEDTLS_SSL_TRANSPORT_STREAM,MBEDTLS_SSL_PRESET_DEFAULT));
    mbedtls_ssl_conf_rng(cfg,random_bytes,nullptr);
    mbedtls_ssl_conf_min_tls_version(cfg,MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(cfg,MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_ciphersuites(cfg,suites);
    mbedtls_ssl_conf_authmode(cfg,MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(cfg,&id.impl_->cert,nullptr);
    if(!client) mbedtls_ssl_conf_cert_req_ca_list(cfg,MBEDTLS_SSL_CERT_REQ_CA_LIST_DISABLED);
    mbedtls_ssl_conf_verify(cfg,&Impl::verify,&s);
    check(mbedtls_ssl_conf_own_cert(cfg,&id.impl_->cert,&id.impl_->key));
    check(mbedtls_ssl_setup(&s.ssl,cfg));
    if(client) check(mbedtls_ssl_set_hostname(&s.ssl,"device.robot.invalid"));
    mbedtls_ssl_set_bio(&s.ssl,s.io.get(),send_cb,recv_cb,nullptr);
}
Tls::~Tls()=default;
Stream::Kind Tls::kind() const {return impl_->io->kind();}
bool Tls::handshake() {
    auto& s=*impl_;
    if(s.ready) return true;
    int rc=mbedtls_ssl_handshake(&s.ssl);
    if(pending(rc)) return false;
    check(rc);
    if(!s.verified || mbedtls_ssl_get_verify_result(&s.ssl) || !mbedtls_ssl_get_peer_cert(&s.ssl))
        throw Error("invalid peer");
    return s.ready=true;
}
Fingerprint Tls::peer() const {
    if(!impl_->ready) throw Error("TLS handshake incomplete");
    return impl_->actual;
}
unsigned Tls::pairing_code() const {
    if(!impl_->ready || !impl_->pairing) throw Error("missing pairing channel");
    static constexpr char label[]="EXPORTER-RobotHost-USB-pairing-v1";
    std::array<uint8_t,4> value{};
    check(mbedtls_ssl_export_keying_material(&impl_->ssl,value.data(),value.size(),
        label,sizeof(label)-1,nullptr,0,0));
    return le32(value,0)%1000000;
}
int Tls::receive(std::span<uint8_t> bytes) {
    if(!impl_->ready || bytes.empty()) throw Error("inactive TLS");
    int n=mbedtls_ssl_read(&impl_->ssl,bytes.data(),bytes.size());
    if(pending(n)) return 0;
    if(n==0) throw Error("TLS closed");
    check(n); return n;
}
void Tls::send(View bytes,unsigned timeout_ms) {
    if(!impl_->ready) throw Error("inactive TLS");
    auto end=GetTickCount64()+timeout_ms;
    while(!bytes.empty()) {
        int n=mbedtls_ssl_write(&impl_->ssl,bytes.data(),std::min<size_t>(bytes.size(),16384));
        if(pending(n)) {
            if(GetTickCount64()>=end) throw Error("TLS write timeout");
            Sleep(1); continue;
        }
        if(n==0) throw Error("closed during write");
        check(n); bytes=bytes.subspan(size_t(n));
    }
}
}
