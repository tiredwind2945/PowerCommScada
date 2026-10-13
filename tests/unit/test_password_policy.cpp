#include "powercommscada/identity/PasswordPolicy.h"
#include <QTest>
using powercommscada::identity::PasswordPolicy;
class TestPasswordPolicy final : public QObject {
    Q_OBJECT
private slots:
    void acceptsPassphrasesWithoutCompositionRules() {
        const PasswordPolicy policy;
        QVERIFY(policy.accepts(u"river mountain power station"));
        QVERIFY(policy.accepts(u"河流山川电站运行账号安全长口令"));
        QVERIFY(!policy.accepts(u"passwordpassword"));
        QVERIFY(!policy.accepts(u"aaaaaaaaaaaaaaaa"));
        QVERIFY(!policy.accepts(u"123456789012345"));
        QVERIFY(!policy.accepts(u"myLongAccountName",u"myLongAccountName"));
    }
    void countsUnicodeCodePointsAndHonorsDeploymentMinimum() {
        const auto fourteen=QString::fromUtf8("😀🚀🌊🌞🌙🎵🌲🌻⚡🔑🛠🌎🐦🐟");
        QVERIFY(fourteen.size()>15);
        QVERIFY(!PasswordPolicy{}.accepts(fourteen));
        QVERIFY(PasswordPolicy{}.accepts(fourteen+QString::fromUtf8("🍀")));
        PasswordPolicy stronger;stronger.minimumCharacters=24;
        QVERIFY(!stronger.accepts(u"this is twenty chars"));
        QVERIFY(stronger.accepts(u"this is a much longer station passphrase"));
        stronger.minimumCharacters=14;QVERIFY(!stronger.valid());
    }
};
QTEST_APPLESS_MAIN(TestPasswordPolicy)
#include "test_password_policy.moc"
