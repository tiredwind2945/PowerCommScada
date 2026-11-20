#pragma once

#include <QRegularExpression>
#include <QString>
#include <QVector>
#include <optional>
#include <algorithm>

namespace PowerComm::ControlWire {
// Bounded base-ten arithmetic for engineering ranges, steps and affine mappings.
// Floating point is used only at the final protocol encoding boundary.
class ExactDecimal final {
public:
    static std::optional<ExactDecimal> parse(QStringView text) {
        static const QRegularExpression syntax(QStringLiteral("\\A(-?)(0|[1-9][0-9]*)(?:\\.([0-9]+))?(?:[eE]([+-]?[0-9]+))?\\z"));
        if(text.isEmpty()||text.size()>768)return {};
        const auto m=syntax.match(text.toString());if(!m.hasMatch())return {};
        bool ok=true;const int exponent=m.captured(4).isEmpty()?0:m.captured(4).toInt(&ok);
        if(!ok||exponent < -1024||exponent > 1024)return {};
        ExactDecimal r;r.negative=!m.captured(1).isEmpty();r.digits=m.captured(2)+m.captured(3);
        r.exponent=exponent-m.captured(3).size();r.normalize();return r;
    }
    int compare(const ExactDecimal &b)const {
        if(negative!=b.negative)return negative?-1:1;
        const int c=magnitudeCompare(*this,b);return negative?-c:c;
    }
    bool isZero()const{return digits=="0";}
    bool isInteger()const{return isZero()||exponent>=0;}
    bool isNegative()const{return negative;}
    // IEC104 normalized values round half away from zero. Decide the tie in
    // decimal arithmetic so values immediately around a half unit stay distinct.
    std::optional<qint64> roundedInteger() const {
        QString whole;
        if (exponent >= 0) {
            if (digits.size() + exponent > 19) return {};
            whole = digits + QString(exponent, '0');
        } else {
            const qsizetype split = digits.size() + exponent;
            whole = split > 0 ? digits.left(split) : QStringLiteral("0");
            if (split >= 0 && digits[split] >= '5') whole = addDigits(whole, QStringLiteral("1"));
        }
        if (negative && whole != "0") whole.prepend('-');
        bool ok = false;
        const auto result = whole.toLongLong(&ok);
        return ok ? std::optional<qint64>(result) : std::nullopt;
    }
    QString string()const {
        if(isZero())return "0";
        auto s=negative?QStringLiteral("-"):QString{};s+=digits;
        if(exponent)s+="e"+QString::number(exponent);return s;
    }
    std::optional<ExactDecimal> add(const ExactDecimal &b)const {
        const int common=std::min(exponent,b.exponent);
        if(digits.size()+exponent-common>4096||b.digits.size()+b.exponent-common>4096)return {};
        auto aDigits=digits+QString(exponent-common,'0'),bDigits=b.digits+QString(b.exponent-common,'0');
        trim(aDigits);trim(bDigits);
        ExactDecimal r;r.exponent=common;
        if(negative==b.negative){r.negative=negative;r.digits=addDigits(aDigits,bDigits);}
        else {const int c=unsignedCompare(aDigits,bDigits);r.negative=c>=0?negative:b.negative;
            r.digits=c>=0?subtractDigits(aDigits,bDigits):subtractDigits(bDigits,aDigits);}
        r.normalize();if(r.digits.size()>768||r.exponent < -2048||r.exponent>2048)return {};return r;
    }
    std::optional<ExactDecimal> subtract(ExactDecimal b)const {if(!b.isZero())b.negative=!b.negative;return add(b);}
    std::optional<ExactDecimal> multiply(const ExactDecimal &b)const {
        if(digits.size()+b.digits.size()>1536)return {};
        QVector<int> work(digits.size()+b.digits.size(),0);
        for(qsizetype i=digits.size();i-->0;)for(qsizetype j=b.digits.size();j-->0;)
            work[i+j+1]+=digits[i].digitValue()*b.digits[j].digitValue();
        for(qsizetype i=work.size();i-->1;){work[i-1]+=work[i]/10;work[i]%=10;}
        ExactDecimal r;r.negative=negative!=b.negative;r.exponent=exponent+b.exponent;r.digits.clear();
        for(const int d:work)r.digits+=QChar('0'+d);r.normalize();
        if(r.digits.size()>768||r.exponent < -2048||r.exponent>2048)return {};return r;
    }
    bool multipleOf(const ExactDecimal &step)const {
        if(step.isZero()||step.negative)return false;
        const int common=std::min(exponent,step.exponent);
        if(digits.size()+exponent-common>4096||step.digits.size()+step.exponent-common>4096)return false;
        const auto dividend=digits+QString(exponent-common,'0'),divisor=step.digits+QString(step.exponent-common,'0');
        QString remainder="0";
        for(const auto c:dividend){remainder+=c;trim(remainder);
            while(unsignedCompare(remainder,divisor)>=0)remainder=subtractDigits(remainder,divisor);}
        return remainder=="0";
    }
private:
    bool negative=false;QString digits="0";int exponent=0;
    static void trim(QString &s){qsizetype n=0;while(n+1<s.size()&&s[n]=='0')++n;if(n)s.remove(0,n);}
    void normalize(){trim(digits);if(digits=="0"){negative=false;exponent=0;return;}
        while(digits.size()>1&&digits.back()=='0'){digits.chop(1);++exponent;}}
    static int unsignedCompare(const QString&a,const QString&b){
        if(a.size()!=b.size())return a.size()<b.size()?-1:1;return a==b?0:a<b?-1:1;}
    static int magnitudeCompare(const ExactDecimal&a,const ExactDecimal&b){
        if(a.isZero()||b.isZero())return a.isZero()?(b.isZero()?0:-1):1;
        const auto am=a.digits.size()+a.exponent,bm=b.digits.size()+b.exponent;
        if(am!=bm)return am<bm?-1:1;const auto n=std::max(a.digits.size(),b.digits.size());
        return unsignedCompare(a.digits.leftJustified(n,'0'),b.digits.leftJustified(n,'0'));}
    static QString addDigits(const QString&a,const QString&b){
        QString r;int carry=0;qsizetype i=a.size(),j=b.size();
        while(i||j||carry){const int v=(i?a[--i].digitValue():0)+(j?b[--j].digitValue():0)+carry;r.prepend(QChar('0'+v%10));carry=v/10;}return r;}
    static QString subtractDigits(const QString&a,const QString&b){
        QString r;int borrow=0;qsizetype i=a.size(),j=b.size();
        while(i){int v=a[--i].digitValue()-(j?b[--j].digitValue():0)-borrow;borrow=v<0;if(borrow)v+=10;r.prepend(QChar('0'+v));}trim(r);return r;}
};
}
