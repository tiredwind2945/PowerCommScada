#pragma once
#include <openssl/bn.h>
#include <memory>
#include <stdexcept>
#include <string>
namespace powercommscada::report {
// Small RAII value wrapper over the already linked OpenSSL arbitrary-precision integer.
class Integer {
 BIGNUM *v=BN_new();
 static BN_CTX *context(){thread_local std::unique_ptr<BN_CTX,decltype(&BN_CTX_free)> c(BN_CTX_new(),BN_CTX_free);return c.get();}
 static void check(int okay){if(!okay)throw std::runtime_error("report integer allocation failed");}
public:
 Integer(){if(!v)throw std::bad_alloc();BN_zero(v);}
 Integer(int n):Integer(){BN_set_word(v,n<0?-static_cast<long long>(n):n);BN_set_negative(v,n<0);}
 explicit Integer(const std::string &s):Integer(){check(BN_dec2bn(&v,s.c_str()));}
 Integer(const Integer &a):Integer(){if(!BN_copy(v,a.v))throw std::bad_alloc();}
 Integer(Integer &&a)noexcept:v(a.v){a.v=nullptr;}
 ~Integer(){BN_free(v);}
 Integer &operator=(Integer a)noexcept{std::swap(v,a.v);return *this;}
 std::string string()const{char *s=BN_bn2dec(v);if(!s)throw std::bad_alloc();std::string result(s);OPENSSL_free(s);return result;}
 friend bool operator<(const Integer&a,const Integer&b){return BN_cmp(a.v,b.v)<0;}
 friend bool operator>(const Integer&a,const Integer&b){return b<a;}
 friend bool operator>=(const Integer&a,const Integer&b){return !(a<b);}
 friend Integer operator-(const Integer&a){Integer r(a);BN_set_negative(r.v,!BN_is_negative(r.v)&&!BN_is_zero(r.v));return r;}
 friend Integer operator+(const Integer&a,const Integer&b){Integer r;check(BN_add(r.v,a.v,b.v));return r;}
 friend Integer operator-(const Integer&a,const Integer&b){Integer r;check(BN_sub(r.v,a.v,b.v));return r;}
 friend Integer operator*(const Integer&a,const Integer&b){Integer r;check(BN_mul(r.v,a.v,b.v,context()));return r;}
 friend Integer operator/(const Integer&a,const Integer&b){Integer r;check(BN_div(r.v,nullptr,a.v,b.v,context()));return r;}
 friend Integer operator%(const Integer&a,const Integer&b){Integer r;check(BN_div(nullptr,r.v,a.v,b.v,context()));return r;}
 Integer &operator*=(const Integer&a){*this=*this*a;return *this;}Integer &operator+=(const Integer&a){*this=*this+a;return *this;}
};
}
