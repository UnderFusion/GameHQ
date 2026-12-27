#include <QtTest>
#include <QUuid>

#include "core/ApplicationMutex.h"

class ApplicationMutexTest : public QObject
{
    Q_OBJECT
private slots:
    void exposesProcessLifetimeSignal();
    void isolatedLifetimeAndReacquisition();
};

void ApplicationMutexTest::exposesProcessLifetimeSignal()
{
    QCOMPARE(QString::fromWCharArray(ApplicationMutex::Name), QStringLiteral("Local\\GameHQApplicationActive"));
    if (ApplicationMutex::isHeld()) {
        // A running GameHQ must retain the real signal throughout this probe.
        ApplicationMutex second;
        QVERIFY(second.m_handle != nullptr);
        QVERIFY(!second.acquired());
        QVERIFY(ApplicationMutex::isHeld());
        return;
    }
    QVERIFY(!ApplicationMutex::isHeld());
    {
        ApplicationMutex first;
        QVERIFY(first.acquired());
        QVERIFY(ApplicationMutex::isHeld());

        ApplicationMutex second;
        QVERIFY(!second.acquired());
        QVERIFY(ApplicationMutex::isHeld());
    }
    QVERIFY(!ApplicationMutex::isHeld());
}

void ApplicationMutexTest::isolatedLifetimeAndReacquisition()
{
    const auto name = (QStringLiteral("Local\\GameHQApplicationMutexTest-")
                       + QUuid::createUuid().toString(QUuid::WithoutBraces)).toStdWString();
    QVERIFY(!ApplicationMutex::isHeld(name.c_str()));
    {
        ApplicationMutex first(name.c_str());
        QVERIFY(first.acquired());
        QVERIFY(ApplicationMutex::isHeld(name.c_str()));
        {
            ApplicationMutex second(name.c_str());
            QVERIFY(second.m_handle != nullptr);
            QVERIFY(!second.acquired());
        }
        QVERIFY(ApplicationMutex::isHeld(name.c_str()));
    }
    QVERIFY(!ApplicationMutex::isHeld(name.c_str()));
    ApplicationMutex next(name.c_str());
    QVERIFY(next.acquired());
}

QTEST_APPLESS_MAIN(ApplicationMutexTest)
#include "tst_applicationmutex.moc"
