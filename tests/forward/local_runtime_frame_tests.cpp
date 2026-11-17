#include <powercomm/forwardwire/LocalRuntimeFrame.h>
#include <powercomm/forwardwire/LocalRuntimeModelTransfer.h>
#include <QCryptographicHash>
#include <QtEndian>
#include <QtTest>

using PowerComm::ForwardWire::LocalRuntimeFrame;
using PowerComm::ForwardWire::LocalRuntimeFrameReader;
using PowerComm::ForwardWire::LocalRuntimeModelTransfer;

class LocalRuntimeFrameTests final : public QObject {
    Q_OBJECT
private slots:
    void fragmentedAndCoalesced() {
        const QJsonObject one{{"schemaVersion",1},{"type","hello"},{"requestId","r1"},{"instanceId","i1"}};
        auto two = one; two["requestId"] = "r2";
        const auto first = LocalRuntimeFrame::encode(one), second = LocalRuntimeFrame::encode(two);
        QVERIFY(!first.isEmpty()); QVERIFY(!second.isEmpty());
        LocalRuntimeFrameReader reader; qsizetype consumed = 0;
        for (int i=0; i<first.size()-1; ++i) {
            QCOMPARE(reader.feed(QByteArrayView(first).sliced(i,1), &consumed),LocalRuntimeFrameReader::Status::NeedMore);
            QCOMPARE(consumed,1);
        }
        QByteArray joined = first.right(1) + second;
        QCOMPARE(reader.feed(joined,&consumed),LocalRuntimeFrameReader::Status::Ready);
        QCOMPARE(consumed,1); QCOMPARE(reader.take(),one);
        QCOMPARE(reader.feed(QByteArrayView(joined).sliced(consumed),&consumed),LocalRuntimeFrameReader::Status::Ready);
        QCOMPARE(reader.take(),two);
    }
    void rejectsOversizeAndMalformed() {
        LocalRuntimeFrameReader reader; qsizetype consumed = 0;
        QByteArray header(4,Qt::Uninitialized); qToBigEndian<quint32>(LocalRuntimeFrame::MaximumPayloadBytes+1,header.data());
        QCOMPARE(reader.feed(header,&consumed),LocalRuntimeFrameReader::Status::Invalid); QCOMPARE(consumed,4);
        QCOMPARE(reader.feed({},&consumed),LocalRuntimeFrameReader::Status::Invalid);
        QJsonObject out; const QByteArray duplicate = R"({"instanceId":"i","requestId":"r","schemaVersion":1,"type":"x","type":"y"})";
        QVERIFY(!LocalRuntimeFrame::decode(duplicate,&out));
        QVERIFY(!LocalRuntimeFrame::decode(R"({ "instanceId":"i","requestId":"r","schemaVersion":1,"type":"x"})",&out));
        QVERIFY(LocalRuntimeFrame::encode(QJsonObject{{"schemaVersion",2},{"type","x"},{"requestId","r"},{"instanceId","i"}}).isEmpty());
    }
    void transferRejectsGapsAndMismatchedDigest() {
        const QByteArray model("abcdef");
        const auto hash = QCryptographicHash::hash(model,QCryptographicHash::Sha256).toHex();
        const QByteArray configHash(64,'a'); LocalRuntimeModelTransfer transfer;
        QVERIFY(!transfer.begin("t1",1,configHash,hash,LocalRuntimeModelTransfer::MaximumModelBytes+1));
        QVERIFY(transfer.begin("t1",1,configHash,hash,model.size()));
        QVERIFY(!transfer.begin("t2",1,configHash,hash,model.size()));
        QVERIFY(transfer.append(u"t1",0,QByteArrayView(model).first(2)));
        QVERIFY(!transfer.append(u"t1",3,QByteArrayView(model).sliced(2))); QVERIFY(!transfer.active());
        QVERIFY(transfer.begin("t1",1,configHash,hash,model.size()));
        QVERIFY(transfer.append(u"t1",0,QByteArrayView("abcdeg",6)));
        QVERIFY(!transfer.finish(u"t1")); QVERIFY(!transfer.active());
        QVERIFY(transfer.begin("t1",2,configHash,hash,model.size()));
        QVERIFY(transfer.append(u"t1",0,QByteArrayView(model).first(2)));
        QVERIFY(transfer.append(u"t1",2,QByteArrayView(model).sliced(2)));
        const auto ready = transfer.finish(u"t1"); QVERIFY(ready.has_value());
        QCOMPARE(ready->model,model); QCOMPARE(ready->generation,2); QCOMPARE(ready->configurationSha256,configHash);
        QVERIFY(!transfer.active());
    }
};
QTEST_GUILESS_MAIN(LocalRuntimeFrameTests)
#include "local_runtime_frame_tests.moc"
