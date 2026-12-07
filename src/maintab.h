// Main window contents, recreated from MainTab (constructor at 0x401ed0).
#pragma once

#include <QThread>
#include <QWidget>

#include <functional>

#include "operations.h"

class QPushButton;
class QProgressBar;
class QTextEdit;

// Runs one operation off the GUI thread and forwards its log/progress.
class Worker : public QThread, public Reporter {
    Q_OBJECT
public:
    using Job = std::function<bool(Reporter &)>;
    explicit Worker(Job job, QObject *parent = nullptr) : QThread(parent), m_job(std::move(job)) {}

    void msg(const QString &text) override { emit sigMsg(text); }
    void ok(const QString &text) override { emit sigOk(text); }
    void err(const QString &text) override { emit sigErr(text); }
    void progress(int value, int maximum) override { emit sigProgress(value, maximum); }

signals:
    void sigMsg(const QString &text);
    void sigOk(const QString &text);
    void sigErr(const QString &text);
    void sigProgress(int value, int maximum);
    void done(bool success);

protected:
    void run() override { emit done(m_job(*this)); }

private:
    Job m_job;
};

class MainTab : public QWidget {
    Q_OBJECT
public:
    explicit MainTab(const QString &port, QWidget *parent = nullptr);

private slots:
    void push_dump_rom();
    void push_flash_rom();
    void push_read_save();
    void push_write_save();
    void push_info();

    void setProgress(int value, int maximum);
    void print_error(bool success);
    void msg(const QString &text);
    void ok(const QString &text);
    void err(const QString &text);

private:
    void start(Worker::Job job, bool reportResult);
    void appendLine(const QString &text, const char *color);
    void setButtonsEnabled(bool enabled);

    QString m_port;
    QPushButton *m_readRom;
    QPushButton *m_writeRom;
    QPushButton *m_readRam;
    QPushButton *m_writeRam;
    QPushButton *m_info;
    QTextEdit *m_console;
    QProgressBar *m_progress;
    bool m_reportResult = false;
};
