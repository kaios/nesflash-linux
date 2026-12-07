#include "maintab.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollBar>
#include <QTextEdit>
#include <QVBoxLayout>

MainTab::MainTab(const QString &port, QWidget *parent) : QWidget(parent), m_port(port)
{
    auto makeButton = [this](const QString &text) {
        auto *b = new QPushButton(text, this);
        b->setFixedSize(200, 44);
        return b;
    };
    m_readRom = makeButton(QStringLiteral("Read ROM"));
    m_writeRom = makeButton(QStringLiteral("Write ROM"));
    m_readRam = makeButton(QStringLiteral("Read RAM"));
    m_writeRam = makeButton(QStringLiteral("Write RAM"));
    m_info = new QPushButton(QStringLiteral("Cart info"), this);
    m_info->setFixedSize(226, 66);

    auto *romBox = new QGroupBox(QStringLiteral("ROM"), this);
    auto *romLayout = new QVBoxLayout(romBox);
    romLayout->addWidget(m_readRom);
    romLayout->addWidget(m_writeRom);
    romBox->setFixedWidth(226);

    auto *ramBox = new QGroupBox(QStringLiteral("RAM"), this);
    auto *ramLayout = new QVBoxLayout(ramBox);
    ramLayout->addWidget(m_readRam);
    ramLayout->addWidget(m_writeRam);
    ramBox->setFixedWidth(226);

    auto *left = new QVBoxLayout;
    left->addWidget(romBox);
    left->addWidget(ramBox);
    left->addWidget(m_info);
    left->addStretch(1);

    m_console = new QTextEdit(this);
    m_console->setReadOnly(true);
    m_console->setMinimumWidth(500);
    QFont mono(QStringLiteral("Courier"));
    mono.setStyleHint(QFont::Monospace);
    mono.setPointSize(9);
    m_console->setFont(mono);

    auto *top = new QHBoxLayout;
    top->addLayout(left);
    top->addWidget(m_console, 1);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 1);
    m_progress->setValue(0);
    m_progress->setFixedHeight(22);

    auto *root = new QVBoxLayout(this);
    root->addLayout(top, 1);
    root->addWidget(m_progress);

    connect(m_readRom, &QPushButton::clicked, this, &MainTab::push_dump_rom);
    connect(m_writeRom, &QPushButton::clicked, this, &MainTab::push_flash_rom);
    connect(m_readRam, &QPushButton::clicked, this, &MainTab::push_read_save);
    connect(m_writeRam, &QPushButton::clicked, this, &MainTab::push_write_save);
    connect(m_info, &QPushButton::clicked, this, &MainTab::push_info);

    msg(QStringLiteral("Flashkit Driver Series started."));
    if (!m_port.isEmpty())
        msg(QStringLiteral("Using port: ") + m_port);
    msg(QString());
}

void MainTab::appendLine(const QString &text, const char *color)
{
    m_console->append(QStringLiteral("<span style=\"color:%1;\">%2</span>")
                          .arg(QLatin1String(color), text.toHtmlEscaped()));
    m_console->verticalScrollBar()->setValue(m_console->verticalScrollBar()->maximum());
}

void MainTab::msg(const QString &text) { appendLine(text, "#000000"); }
void MainTab::ok(const QString &text) { appendLine(text, "#007000"); }
void MainTab::err(const QString &text) { appendLine(text, "#c00000"); }

void MainTab::setProgress(int value, int maximum)
{
    m_progress->setMinimum(0);
    m_progress->setMaximum(maximum);
    m_progress->setValue(value);
}

void MainTab::setButtonsEnabled(bool enabled)
{
    for (QPushButton *b : {m_readRom, m_writeRom, m_readRam, m_writeRam, m_info})
        b->setEnabled(enabled);
}

void MainTab::print_error(bool success)
{
    if (m_reportResult) {
        if (success)
            ok(QStringLiteral(">Success!"));
        else
            err(QStringLiteral(">Operation failure."));
    }
    m_console->append(QStringLiteral("<hr>"));
    if (m_progress->maximum() == 0)
        setProgress(0, 1);
    setButtonsEnabled(true);
}

void MainTab::start(Worker::Job job, bool reportResult)
{
    m_reportResult = reportResult;
    setButtonsEnabled(false);
    auto *w = new Worker(std::move(job), this);
    connect(w, &Worker::sigMsg, this, &MainTab::msg);
    connect(w, &Worker::sigOk, this, &MainTab::ok);
    connect(w, &Worker::sigErr, this, &MainTab::err);
    connect(w, &Worker::sigProgress, this, &MainTab::setProgress);
    connect(w, &Worker::done, this, &MainTab::print_error);
    connect(w, &QThread::finished, w, &QObject::deleteLater);
    w->start();
}

void MainTab::push_dump_rom()
{
    QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Dump ROM to..."), QString(),
                                                QStringLiteral("NES ROM (*.nes)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty()) // the Windows dialog appends it automatically
        path += QStringLiteral(".nes");
    const QString port = m_port;
    start([port, path](Reporter &r) { return ops::readRom(port, path, r); }, true);
}

void MainTab::push_flash_rom()
{
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Get ROM File."), QString(),
                                                      QStringLiteral("NES ROM (*.nes)"));
    if (path.isEmpty())
        return;
    const QString port = m_port;
    start([port, path](Reporter &r) { return ops::writeRom(port, path, r); }, true);
}

void MainTab::push_read_save()
{
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Read SAVE to..."), QString(),
                                                      QStringLiteral("NES SAVE (*.sav *.srm)"));
    if (path.isEmpty()) {
        msg(QStringLiteral("Cancelled."));
        m_console->append(QStringLiteral("<hr>"));
        return;
    }
    const QString port = m_port;
    start([port, path](Reporter &r) { return ops::readRam(port, path, r); }, false);
}

void MainTab::push_write_save()
{
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Write SAVE from..."), QString(),
                                                      QStringLiteral("NES SAVE (*.sav *.srm)"));
    if (path.isEmpty()) {
        msg(QStringLiteral("Cancelled."));
        m_console->append(QStringLiteral("<hr>"));
        return;
    }
    const QString port = m_port;
    start([port, path](Reporter &r) { return ops::writeRam(port, path, r); }, false);
}

void MainTab::push_info()
{
    const QString port = m_port;
    start([port](Reporter &r) { return ops::cartInfo(port, r); }, false);
}
