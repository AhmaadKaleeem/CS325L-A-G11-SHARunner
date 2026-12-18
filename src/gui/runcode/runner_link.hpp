#pragma once
#include <QObject>
#include <QStringList>

// The seam between the controller and the Runner. RunnerClient talks to the real Runner.
// Tests use a fake link.
class RunnerLink : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    // Start the Runner if it is not running. Return false when it cannot start.
    virtual bool ensureStarted() = 0;
    virtual bool isUp() const = 0;
    // The Runner session root. Custom files go under <root>/stage/<id>/.
    virtual QString sessionRoot() const = 0;
    // Send one frame. The link adds the LF.
    virtual void send(const QString& frame) = 0;

signals:
    void frame(const QStringList& fields);
    void down();
};
