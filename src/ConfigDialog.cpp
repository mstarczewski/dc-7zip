#include "ConfigDialog.h"
#include "PasswordCache.h"
#include "Settings.h"
#include "SevenZipLibrary.h"
#include "UtfUtils.h"

#ifdef DC7ZIP_HAVE_QT6
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QThread>
#include <QVBoxLayout>
#include <QWidget>
#endif

#include <algorithm>
#include <cmath>
#include <sstream>
#include <thread>
#include <unordered_set>

namespace {

#ifdef DC7ZIP_HAVE_QT6
QString formatTtlHuman(int seconds) {
    if (seconds <= 0) return QStringLiteral("0 s");
    if (seconds % 3600 == 0) {
        return QStringLiteral("%1 h").arg(seconds / 3600);
    }
    if (seconds % 60 == 0) {
        return QStringLiteral("%1 min").arg(seconds / 60);
    }
    return QStringLiteral("%1 s").arg(seconds);
}

QString formatMemMb(uint64_t mb) {
    if (mb >= 1024) {
        const double gb = static_cast<double>(mb) / 1024.0;
        return QStringLiteral("%1 GB").arg(gb, 0, 'f', gb >= 10.0 ? 0 : 1);
    }
    return QStringLiteral("%1 MB").arg(std::max<uint64_t>(mb, 1));
}

uint64_t parseDictMb(const QString& dictStr, int level) {
    const QString s = dictStr.trimmed().toLower();
    if (!s.isEmpty()) {
        bool ok = false;
        if (s.endsWith(QLatin1Char('g'))) {
            uint64_t n = s.left(s.size() - 1).toULongLong(&ok);
            if (ok && n > 0) return n * 1024ULL;
        } else if (s.endsWith(QLatin1Char('m'))) {
            uint64_t n = s.left(s.size() - 1).toULongLong(&ok);
            if (ok && n > 0) return n;
        } else if (s.endsWith(QLatin1Char('k'))) {
            uint64_t n = s.left(s.size() - 1).toULongLong(&ok);
            if (ok && n > 0) return std::max<uint64_t>(1, n / 1024ULL);
        }
    }
    // Official 7-Zip default LZMA/LZMA2 dictionary size per compression level
    switch (level) {
        case 0: return 0;
        case 1: return 1;
        case 2:
        case 3: return 1;
        case 4:
        case 5: return 16;
        case 6:
        case 7: return 32;
        default: return 64;
    }
}

QString estimateRamText(int level, const QString& method7z, const QString& dictStr, int threadsCfg) {
    const int hwThreads = std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
    const int effectiveThreads = (threadsCfg > 0) ? threadsCfg : hwThreads;
    const QString m = method7z.toLower();

    if (level == 0 || m == QStringLiteral("copy")) {
        return QStringLiteral("~4 MB pack / ~4 MB unpack (Store mode, %1 CPU threads)").arg(effectiveThreads);
    }
    if (m == QStringLiteral("deflate")) {
        return QStringLiteral("~%1 pack / ~4 MB unpack (%2 threads)")
            .arg(formatMemMb(static_cast<uint64_t>(effectiveThreads) * 2 + 4))
            .arg(effectiveThreads);
    }
    if (m == QStringLiteral("bzip2")) {
        return QStringLiteral("~%1 pack / ~8 MB unpack (%2 threads)")
            .arg(formatMemMb(static_cast<uint64_t>(effectiveThreads) * 10 + 4))
            .arg(effectiveThreads);
    }
    if (m == QStringLiteral("ppmd")) {
        const uint64_t memMb = (level >= 9) ? 192 : (level >= 7 ? 64 : 16);
        return QStringLiteral("~%1 pack / ~%2 unpack (single-stream PPMd)")
            .arg(formatMemMb(memMb + 8))
            .arg(formatMemMb(memMb + 4));
    }

    const uint64_t dictMb = std::max<uint64_t>(1, parseDictMb(dictStr, level));
    const uint64_t unpackMb = dictMb + 4;
    if (m == QStringLiteral("lzma")) {
        // Classic LZMA uses up to 2 threads for one stream (~11.5x dict + overhead)
        const uint64_t packMb = static_cast<uint64_t>(std::ceil(dictMb * 11.5)) + 16;
        return QStringLiteral("~%1 pack / ~%2 unpack (LZMA, up to 2 threads)")
            .arg(formatMemMb(packMb))
            .arg(formatMemMb(unpackMb));
    }
    // LZMA2: each block coder pair uses ~2 threads and ~(11.5 * dict + block buffer) MB
    const uint64_t blocks = std::max<uint64_t>(1, static_cast<uint64_t>((effectiveThreads + 1) / 2));
    const uint64_t perBlockMb = static_cast<uint64_t>(std::ceil(dictMb * 11.5)) + 16;
    const uint64_t packMb = blocks * perBlockMb;
    return QStringLiteral("~%1 pack / ~%2 unpack (%3 threads, %4 MB dict)")
        .arg(formatMemMb(packMb))
        .arg(formatMemMb(unpackMb))
        .arg(effectiveThreads)
        .arg(dictMb);
}

void showSupportedFormatsDialog(QWidget* parent) {
    auto& lib = SevenZipLibrary::instance();
    lib.ensureLoaded();
    auto snap = lib.formatsSnapshot();

    QDialog dlg(parent);
    dlg.setWindowTitle(QStringLiteral("dc-7zip — Supported Formats (%1)").arg(snap ? snap->size() : 0));
    dlg.resize(620, 480);

    auto* root = new QVBoxLayout(&dlg);

    auto* filterEdit = new QLineEdit(&dlg);
    filterEdit->setPlaceholderText(QStringLiteral("Filter by format name or extension (e.g. 7z, iso, zst, rar)..."));
    filterEdit->setClearButtonEnabled(true);
    root->addWidget(filterEdit);

    auto* table = new QTableWidget(&dlg);
    table->setColumnCount(3);
    table->setHorizontalHeaderLabels({QStringLiteral("Format"), QStringLiteral("Extensions"), QStringLiteral("Mode")});
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    table->verticalHeader()->setVisible(false);
    table->horizontalHeader()->setStretchLastSection(false);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);

    std::vector<FormatInfo> sorted;
    if (snap) sorted = *snap;
    std::sort(sorted.begin(), sorted.end(), [](const FormatInfo& a, const FormatInfo& b) {
        return utf::toLowerAscii(a.name) < utf::toLowerAscii(b.name);
    });

    table->setRowCount(static_cast<int>(sorted.size()));
    std::vector<std::string> allExtsOrdered;
    std::unordered_set<std::string> seenExts;

    for (size_t i = 0; i < sorted.size(); ++i) {
        const auto& f = sorted[i];
        QStringList extList;
        for (const auto& e : f.extensions) {
            extList << QString::fromStdString(e);
            if (!e.empty() && seenExts.insert(e).second) {
                allExtsOrdered.push_back(e);
            }
        }
        table->setItem(static_cast<int>(i), 0, new QTableWidgetItem(QString::fromStdString(f.name)));
        table->setItem(static_cast<int>(i), 1, new QTableWidgetItem(extList.join(QStringLiteral(" "))));
        table->setItem(static_cast<int>(i), 2, new QTableWidgetItem(
            f.updatable ? QStringLiteral("Read / Write") : QStringLiteral("Read only")));
    }
    table->setSortingEnabled(true);
    root->addWidget(table, 1);

    QObject::connect(filterEdit, &QLineEdit::textChanged, table, [table](const QString& text) {
        const QString needle = text.trimmed().toLower();
        for (int r = 0; r < table->rowCount(); ++r) {
            const bool match = needle.isEmpty()
                || table->item(r, 0)->text().toLower().contains(needle)
                || table->item(r, 1)->text().toLower().contains(needle)
                || table->item(r, 2)->text().toLower().contains(needle);
            table->setRowHidden(r, !match);
        }
    });

    auto* btnRow = new QHBoxLayout();
    auto* copyRecBtn = new QPushButton(QStringLiteral("Copy recommended WCX extensions"), &dlg);
    auto* copyAllBtn = new QPushButton(QStringLiteral("Copy all extensions"), &dlg);
    auto* closeBtn   = new QPushButton(QStringLiteral("Close"), &dlg);
    btnRow->addWidget(copyRecBtn);
    btnRow->addWidget(copyAllBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(closeBtn);
    root->addLayout(btnRow);

    QObject::connect(copyRecBtn, &QPushButton::clicked, &dlg, [&]() {
        static const QString kRecommended = QStringLiteral(
            "7z;zip;rar;tar;gz;tgz;xz;txz;bz2;tbz2;zst;tzst;wim;iso;udf;cab;deb;rpm;"
            "squashfs;vhd;vhdx;vdi;vmdk;qcow2;dmg;chm;msi;arj;lzh;lha;cpio;xar;lzma;001");
        if (auto* cb = QApplication::clipboard()) {
            cb->setText(kRecommended);
        }
        QMessageBox::information(&dlg, QStringLiteral("dc-7zip"),
                                 QStringLiteral("Copied recommended WCX extension list to clipboard."));
    });

    QObject::connect(copyAllBtn, &QPushButton::clicked, &dlg, [&]() {
        QStringList list;
        for (const auto& e : allExtsOrdered) list << QString::fromStdString(e);
        if (auto* cb = QApplication::clipboard()) {
            cb->setText(list.join(QLatin1Char(';')));
        }
        QMessageBox::information(&dlg, QStringLiteral("dc-7zip"),
                                 QStringLiteral("Copied %1 extensions to clipboard.").arg(list.size()));
    });

    QObject::connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
    dlg.exec();
}
#endif

} // namespace

bool canShowQtPasswordDialog() {
#ifdef DC7ZIP_HAVE_QT6
    return qApp != nullptr;
#else
    return false;
#endif
}

std::optional<PasswordPromptResult> showQtPasswordDialog(const std::string& archiveName,
                                                         const std::string& reason,
                                                         int cacheTtlSec,
                                                         bool defaultRemember) {
#ifdef DC7ZIP_HAVE_QT6
    if (!qApp) return std::nullopt;

    std::optional<PasswordPromptResult> result;
    auto runOnUiThread = [&]() {
        QWidget* parent = QApplication::activeModalWidget();
        if (!parent) parent = QApplication::activeWindow();

        QDialog dlg(parent);
        dlg.setWindowTitle(QStringLiteral("dc-7zip — Password"));
        dlg.setMinimumWidth(380);

        auto* layout = new QVBoxLayout(&dlg);

        if (!reason.empty()) {
            auto* reasonLbl = new QLabel(QString::fromStdString(reason), &dlg);
            reasonLbl->setWordWrap(true);
            layout->addWidget(reasonLbl);
        }

        auto* fileLbl = new QLabel(QStringLiteral("<b>%1</b>").arg(QString::fromStdString(archiveName).toHtmlEscaped()), &dlg);
        fileLbl->setWordWrap(true);
        layout->addWidget(fileLbl);

        auto* pwdEdit = new QLineEdit(&dlg);
        pwdEdit->setEchoMode(QLineEdit::Password);
        pwdEdit->setPlaceholderText(QStringLiteral("Password"));
        layout->addWidget(pwdEdit);

        auto* showCheck = new QCheckBox(QStringLiteral("Show password"), &dlg);
        QObject::connect(showCheck, &QCheckBox::toggled, pwdEdit, [pwdEdit](bool checked) {
            pwdEdit->setEchoMode(checked ? QLineEdit::Normal : QLineEdit::Password);
        });
        layout->addWidget(showCheck);

        auto* rememberCheck = new QCheckBox(&dlg);
        if (cacheTtlSec > 0) {
            rememberCheck->setText(QStringLiteral("Remember password (for %1)").arg(formatTtlHuman(cacheTtlSec)));
            rememberCheck->setChecked(defaultRemember);
        } else {
            rememberCheck->setText(QStringLiteral("Remember password (disabled — TTL is 0 in settings)"));
            rememberCheck->setChecked(false);
            rememberCheck->setEnabled(false);
        }
        layout->addWidget(rememberCheck);

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        layout->addWidget(buttons);

        pwdEdit->setFocus();

        if (dlg.exec() == QDialog::Accepted) {
            QByteArray utf8 = pwdEdit->text().toUtf8();
            PasswordPromptResult res;
            res.password.assign(utf8.constData(), static_cast<size_t>(utf8.size()));
            res.remember = (cacheTtlSec > 0) && rememberCheck->isChecked();
            if (!utf8.isEmpty()) {
                volatile char* p = utf8.data();
                for (int i = 0; i < utf8.size(); ++i) p[i] = 0;
            }
            result = std::move(res);
        }
        pwdEdit->clear();
    };

    if (QThread::currentThread() == qApp->thread()) {
        runOnUiThread();
    } else {
        QMetaObject::invokeMethod(qApp, runOnUiThread, Qt::BlockingQueuedConnection);
    }
    return result;
#else
    (void)archiveName; (void)reason; (void)cacheTtlSec; (void)defaultRemember;
    return std::nullopt;
#endif
}

void showConfigDialog(HWND parentWin) {
    (void)parentWin;
#ifdef DC7ZIP_HAVE_QT6
    if (!qApp) {
        auto& lib = SevenZipLibrary::instance();
        lib.ensureLoaded();
        PasswordCache::instance().showMessage(
            "Qt6 application instance is not available.\nConfig INI: " + Settings::instance().iniPath(),
            "dc-7zip", DC_MB_OK | DC_MB_ICONINFORMATION);
        return;
    }
    // Note: In Double Commander (Lazarus LCLQt6), WCX ConfigurePacker's Parent HWND
    // is a Pascal TQtWidget* handle, NOT a raw C++ QWidget*. Query Qt directly for
    // the real active modal/top-level QWidget* to avoid an access violation.
    QWidget* parent = QApplication::activeModalWidget();
    if (!parent) parent = QApplication::activeWindow();
    QDialog dlg(parent);
    dlg.setWindowTitle(QStringLiteral("dc-7zip — Configuration"));
    dlg.setMinimumWidth(560);

    Dc7ZipConfig cfg = Settings::instance().load();
    auto& lib = SevenZipLibrary::instance();
    lib.ensureLoaded();

    auto* root = new QVBoxLayout(&dlg);
    auto* tabs = new QTabWidget(&dlg);

    // ========================================================================
    // Tab 1: Compression (Presets + Method/Dict/Word/Solid + Live RAM calc)
    // ========================================================================
    auto* compTab = new QWidget(tabs);
    auto* compLayout = new QFormLayout(compTab);
    compLayout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    compLayout->setRowWrapPolicy(QFormLayout::DontWrapRows);

    auto* presetCombo = new QComboBox(compTab);
    presetCombo->addItem(QStringLiteral("Custom / Current settings"), QStringLiteral("custom"));
    presetCombo->addItem(QStringLiteral("Balanced (default — LZMA2, level 5, solid)"), QStringLiteral("balanced"));
    presetCombo->addItem(QStringLiteral("Fast backup (LZMA2, level 3, 16 MB dict, 256 MB solid)"), QStringLiteral("fast"));
    presetCombo->addItem(QStringLiteral("Maximum compression (LZMA2, level 9, 64 MB dict, fb=64, 4 GB solid)"), QStringLiteral("max"));
    presetCombo->addItem(QStringLiteral("Fast updates / F5 & F8 (LZMA2, level 5, non-solid)"), QStringLiteral("update"));
    presetCombo->addItem(QStringLiteral("Encrypted vault — Store only (level 0, non-solid, -mhe=on)"), QStringLiteral("vault"));
    presetCombo->setToolTip(QStringLiteral(
        "Quickly apply a tested profile for compression, dictionary, solid mode and encryption.\n"
        "You can still tweak any individual setting afterwards."));
    compLayout->addRow(QStringLiteral("Preset:"), presetCombo);

    auto* levelCombo = new QComboBox(compTab);
    levelCombo->addItem(QStringLiteral("0 — Store (no compression)"), 0);
    levelCombo->addItem(QStringLiteral("1 — Fastest"), 1);
    levelCombo->addItem(QStringLiteral("3 — Fast"), 3);
    levelCombo->addItem(QStringLiteral("5 — Normal (default)"), 5);
    levelCombo->addItem(QStringLiteral("7 — Maximum"), 7);
    levelCombo->addItem(QStringLiteral("9 — Ultra"), 9);
    int lvlIdx = levelCombo->findData(cfg.compressionLevel);
    if (lvlIdx < 0) {
        levelCombo->addItem(QString::number(cfg.compressionLevel), cfg.compressionLevel);
        lvlIdx = levelCombo->count() - 1;
    }
    levelCombo->setCurrentIndex(lvlIdx);
    levelCombo->setToolTip(QStringLiteral(
        "Higher levels produce smaller archives but take more CPU time and RAM.\n"
        "Use 0 (Store) for already-compressed files (PDF, JPG, MP4, DOCX) when you just want fast encryption."));
    compLayout->addRow(QStringLiteral("Compression level:"), levelCombo);

    auto* m7zCombo = new QComboBox(compTab);
    m7zCombo->addItems({QStringLiteral("LZMA2"), QStringLiteral("LZMA"), QStringLiteral("PPMd"),
                        QStringLiteral("BZip2"), QStringLiteral("Deflate"), QStringLiteral("Copy")});
    m7zCombo->setCurrentText(QString::fromStdString(cfg.method7z));
    m7zCombo->setToolTip(QStringLiteral(
        "LZMA2: best all-round multithreaded compression (recommended).\n"
        "PPMd: specialized for plain text/logs.\n"
        "Copy: store without compression."));
    compLayout->addRow(QStringLiteral("7z method:"), m7zCombo);

    auto* dictCombo = new QComboBox(compTab);
    dictCombo->addItem(QStringLiteral("Auto (based on level)"), QString());
    dictCombo->addItem(QStringLiteral("4 MB"), QStringLiteral("4m"));
    dictCombo->addItem(QStringLiteral("16 MB"), QStringLiteral("16m"));
    dictCombo->addItem(QStringLiteral("32 MB"), QStringLiteral("32m"));
    dictCombo->addItem(QStringLiteral("64 MB"), QStringLiteral("64m"));
    dictCombo->addItem(QStringLiteral("128 MB"), QStringLiteral("128m"));
    dictCombo->addItem(QStringLiteral("256 MB"), QStringLiteral("256m"));
    dictCombo->addItem(QStringLiteral("512 MB"), QStringLiteral("512m"));
    int dictIdx = dictCombo->findData(QString::fromStdString(cfg.dictSize));
    if (dictIdx < 0 && !cfg.dictSize.empty()) {
        dictCombo->addItem(QString::fromStdString(cfg.dictSize), QString::fromStdString(cfg.dictSize));
        dictIdx = dictCombo->count() - 1;
    }
    dictCombo->setCurrentIndex(std::max(0, dictIdx));
    dictCombo->setToolTip(QStringLiteral(
        "LZMA/LZMA2 dictionary size (7z -md=). Larger dictionaries find longer matches\n"
        "and shrink repetitive data, at the cost of higher RAM usage (shown below)."));
    compLayout->addRow(QStringLiteral("7z dictionary size:"), dictCombo);

    auto* wordCombo = new QComboBox(compTab);
    wordCombo->addItem(QStringLiteral("Auto (based on level)"), 0);
    wordCombo->addItem(QStringLiteral("16"), 16);
    wordCombo->addItem(QStringLiteral("32"), 32);
    wordCombo->addItem(QStringLiteral("64 (good for Ultra)"), 64);
    wordCombo->addItem(QStringLiteral("128"), 128);
    wordCombo->addItem(QStringLiteral("273 (maximum)"), 273);
    int wordIdx = wordCombo->findData(cfg.wordSize);
    if (wordIdx < 0 && cfg.wordSize > 0) {
        wordCombo->addItem(QString::number(cfg.wordSize), cfg.wordSize);
        wordIdx = wordCombo->count() - 1;
    }
    wordCombo->setCurrentIndex(std::max(0, wordIdx));
    wordCombo->setToolTip(QStringLiteral(
        "Fast bytes / word size (7z -mfb=). Higher values (e.g. 64 or 128) improve\n"
        "compression on source code and repetitive text without increasing RAM usage."));
    compLayout->addRow(QStringLiteral("Word size (fb):"), wordCombo);

    auto* solidCombo = new QComboBox(compTab);
    solidCombo->addItem(QStringLiteral("Auto (default solid)"), QString());
    solidCombo->addItem(QStringLiteral("Off (non-solid — fastest F5/F8 updates)"), QStringLiteral("off"));
    solidCombo->addItem(QStringLiteral("16 MB"), QStringLiteral("16m"));
    solidCombo->addItem(QStringLiteral("64 MB"), QStringLiteral("64m"));
    solidCombo->addItem(QStringLiteral("256 MB"), QStringLiteral("256m"));
    solidCombo->addItem(QStringLiteral("1 GB"), QStringLiteral("1g"));
    solidCombo->addItem(QStringLiteral("4 GB"), QStringLiteral("4g"));
    solidCombo->addItem(QStringLiteral("Solid (all files in one block)"), QStringLiteral("on"));
    int solidIdx = solidCombo->findData(QString::fromStdString(cfg.solidBlockSize));
    if (solidIdx < 0 && !cfg.solidBlockSize.empty()) {
        solidCombo->addItem(QString::fromStdString(cfg.solidBlockSize), QString::fromStdString(cfg.solidBlockSize));
        solidIdx = solidCombo->count() - 1;
    }
    solidCombo->setCurrentIndex(std::max(0, solidIdx));
    solidCombo->setToolTip(QStringLiteral(
        "Solid archives compress multiple similar files together for much smaller sizes.\n"
        "Choose 'Off (non-solid)' if you frequently add, overwrite or delete single files with F5/F8."));
    compLayout->addRow(QStringLiteral("7z solid block:"), solidCombo);

    auto* mzipCombo = new QComboBox(compTab);
    mzipCombo->addItems({QStringLiteral("Deflate"), QStringLiteral("Deflate64"),
                         QStringLiteral("BZip2"), QStringLiteral("LZMA"), QStringLiteral("Copy")});
    mzipCombo->setCurrentText(QString::fromStdString(cfg.methodZip));
    mzipCombo->setToolTip(QStringLiteral(
        "Compression method used when creating or updating .zip archives.\n"
        "Deflate offers universal compatibility with every ZIP tool."));
    compLayout->addRow(QStringLiteral("ZIP method:"), mzipCombo);

    auto* threadsSpin = new QSpinBox(compTab);
    threadsSpin->setRange(0, 256);
    threadsSpin->setSpecialValueText(QStringLiteral("Auto (%1 cores)").arg(
        std::max(1u, std::thread::hardware_concurrency())));
    threadsSpin->setValue(cfg.threads);
    threadsSpin->setToolTip(QStringLiteral(
        "Number of CPU threads for compression (7z -mmt=).\n"
        "Lowering threads reduces peak RAM usage with large dictionaries."));
    compLayout->addRow(QStringLiteral("CPU threads:"), threadsSpin);

    auto* ramEdit = new QLineEdit(compTab);
    ramEdit->setReadOnly(true);
    ramEdit->setFrame(false);
    ramEdit->setStyleSheet(QStringLiteral("QLineEdit { background: transparent; font-weight: 600; }"));
    ramEdit->setToolTip(QStringLiteral(
        "Approximate peak RAM usage for 7z compression and decompression based on level, method, dictionary and threads."));
    compLayout->addRow(QStringLiteral("Estimated RAM:"), ramEdit);

    tabs->addTab(compTab, QStringLiteral("Compression"));

    // ========================================================================
    // Tab 2: Packing & Filters (hc, f, POSIX, timestamps, symlinks, excludes)
    // ========================================================================
    auto* packTab = new QWidget(tabs);
    auto* packLayout = new QFormLayout(packTab);
    packLayout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    packLayout->setRowWrapPolicy(QFormLayout::DontWrapRows);

    auto* hcCheck = new QCheckBox(QStringLiteral("Compress archive headers (-mhc=on)"), packTab);
    hcCheck->setChecked(cfg.compressHeaders);
    hcCheck->setToolTip(QStringLiteral(
        "Compresses the file list / metadata inside 7z archives (recommended).\n"
        "Unchecking slightly speeds up opening huge archives with tens of thousands of files."));
    packLayout->addRow(QString(), hcCheck);

    auto* filterCheck = new QCheckBox(QStringLiteral("Executable filters — BCJ / BCJ2 (-mf=on)"), packTab);
    filterCheck->setChecked(cfg.executableFilters);
    filterCheck->setToolTip(QStringLiteral(
        "Pre-processes x86/ARM/RISC-V executables and shared libraries (.so/.exe/.dll)\n"
        "for noticeably better compression ratios."));
    packLayout->addRow(QString(), filterCheck);

    auto* posixCheck = new QCheckBox(QStringLiteral("Preserve POSIX file permissions"), packTab);
    posixCheck->setChecked(cfg.preservePosixAttrs);
    posixCheck->setToolTip(QStringLiteral(
        "Saves and restores Unix permission bits (rwx) when packing and extracting."));
    packLayout->addRow(QString(), posixCheck);

    auto* allTimesCheck = new QCheckBox(QStringLiteral("Store creation & access timestamps (ctime / atime)"), packTab);
    allTimesCheck->setChecked(cfg.storeAllTimestamps);
    allTimesCheck->setToolTip(QStringLiteral(
        "Unchecked (default): stores only modification time (mtime) for smaller headers and better privacy.\n"
        "Checked: also stores ctime and atime."));
    packLayout->addRow(QString(), allTimesCheck);

    auto* symlinkCombo = new QComboBox(packTab);
    symlinkCombo->addItem(QStringLiteral("Store as symbolic links (default)"), false);
    symlinkCombo->addItem(QStringLiteral("Follow symlinks (pack target files/dirs)"), true);
    symlinkCombo->setCurrentIndex(cfg.followSymlinks ? 1 : 0);
    symlinkCombo->setToolTip(QStringLiteral(
        "Choose whether symbolic links are preserved as links inside the archive\n"
        "or dereferenced to pack the actual target file content (cycle-safe)."));
    packLayout->addRow(QStringLiteral("Symbolic links:"), symlinkCombo);

    auto* excludeEdit = new QLineEdit(QString::fromStdString(cfg.excludePatterns), packTab);
    excludeEdit->setPlaceholderText(QStringLiteral("e.g. .git;*.tmp;node_modules;__pycache__"));
    excludeEdit->setClearButtonEnabled(true);
    excludeEdit->setToolTip(QStringLiteral(
        "Semicolon-separated wildcard patterns (* and ?) to skip automatically when packing.\n"
        "Matching directories (e.g. .git or node_modules) are pruned without traversing into them."));
    packLayout->addRow(QStringLiteral("Exclude patterns:"), excludeEdit);

    auto* customEdit = new QLineEdit(QString::fromStdString(cfg.customParams), packTab);
    customEdit->setPlaceholderText(QStringLiteral("Optional raw 7z properties, e.g. lc=4 lp=0 pb=2"));
    customEdit->setClearButtonEnabled(true);
    customEdit->setToolTip(QStringLiteral(
        "Space-separated extra properties passed directly to 7z.so ISetProperties.\n"
        "Invalid properties are safely ignored without affecting header encryption (-mhe)."));
    packLayout->addRow(QStringLiteral("Custom 7z params:"), customEdit);

    tabs->addTab(packTab, QStringLiteral("Packing && Filters"));

    // ========================================================================
    // Tab 3: Encryption & 7z.so Library
    // ========================================================================
    auto* secTab = new QWidget(tabs);
    auto* secRoot = new QVBoxLayout(secTab);

    auto* secGroup = new QGroupBox(QStringLiteral("Encryption & Password Cache"), secTab);
    auto* secLayout = new QFormLayout(secGroup);
    secLayout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    secLayout->setRowWrapPolicy(QFormLayout::DontWrapRows);

    auto* mheCheck = new QCheckBox(QStringLiteral("Encrypt 7z file names / headers (-mhe=on)"), secGroup);
    mheCheck->setChecked(cfg.encryptHeaders);
    mheCheck->setToolTip(QStringLiteral(
        "Hides file names, directory structure and sizes inside encrypted .7z archives\n"
        "until the correct password is entered."));
    secLayout->addRow(QString(), mheCheck);

    auto* zipEncCombo = new QComboBox(secGroup);
    zipEncCombo->addItems({QStringLiteral("AES256"), QStringLiteral("ZipCrypto")});
    zipEncCombo->setCurrentText(QString::fromStdString(cfg.zipEncryption));
    zipEncCombo->setToolTip(QStringLiteral(
        "AES256: strong modern encryption (recommended).\n"
        "ZipCrypto: weak legacy encryption for compatibility with old unzip tools."));
    secLayout->addRow(QStringLiteral("ZIP encryption:"), zipEncCombo);

    auto* ttlSpin = new QSpinBox(secGroup);
    ttlSpin->setRange(0, 86400);
    ttlSpin->setSingleStep(60);
    ttlSpin->setSuffix(QStringLiteral(" s"));
    ttlSpin->setSpecialValueText(QStringLiteral("Disabled (always ask)"));
    ttlSpin->setValue(cfg.passwordCacheTtlSec);
    ttlSpin->setToolTip(QStringLiteral(
        "How long remembered passwords stay in RAM (never written to disk).\n"
        "Set to 0 to always ask on every operation."));
    secLayout->addRow(QStringLiteral("Password cache TTL:"), ttlSpin);

    auto* remDefaultCheck = new QCheckBox(QStringLiteral("Check \"Remember password\" by default"), secGroup);
    remDefaultCheck->setChecked(cfg.rememberPasswordDefault);
    remDefaultCheck->setToolTip(QStringLiteral(
        "Initial state of the 'Remember password' checkbox in the password prompt dialog."));
    secLayout->addRow(QString(), remDefaultCheck);

    auto* clearPwdBtn = new QPushButton(QStringLiteral("Clear cached passwords now"), secGroup);
    clearPwdBtn->setToolTip(QStringLiteral("Immediately zero and remove all cached passwords from RAM."));
    QObject::connect(clearPwdBtn, &QPushButton::clicked, &dlg, [&]() {
        const size_t count = PasswordCache::instance().clearAll();
        const QString msg = count > 0
            ? QStringLiteral("Wiped %1 cached archive password(s) from memory.").arg(count)
            : QStringLiteral("Password cache was already empty.");
        QMessageBox::information(&dlg, QStringLiteral("dc-7zip"), msg);
    });
    secLayout->addRow(QString(), clearPwdBtn);
    secRoot->addWidget(secGroup);

    auto* engineGroup = new QGroupBox(QStringLiteral("7-Zip Library (7z.so)"), secTab);
    auto* engineLayout = new QFormLayout(engineGroup);
    engineLayout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    engineLayout->setRowWrapPolicy(QFormLayout::DontWrapRows);

    auto* libRow = new QHBoxLayout();
    auto* libEdit = new QLineEdit(QString::fromStdString(cfg.libraryPath), engineGroup);
    libEdit->setPlaceholderText(QStringLiteral("Auto-detect (/usr/lib/7zip/7z.so)"));
    libEdit->setToolTip(QStringLiteral("Leave empty to auto-detect /usr/lib/7zip/7z.so."));
    auto* browseBtn = new QPushButton(QStringLiteral("Browse..."), engineGroup);
    auto* reloadBtn = new QPushButton(QStringLiteral("Reload"), engineGroup);
    libRow->addWidget(libEdit, 1);
    libRow->addWidget(browseBtn);
    libRow->addWidget(reloadBtn);
    engineLayout->addRow(QStringLiteral("Library path:"), libRow);

    auto statusText = [&]() -> QString {
        if (lib.isLoaded()) {
            return QStringLiteral("Loaded: %1 (%2 formats)")
                .arg(QString::fromStdString(lib.loadedPath()))
                .arg(lib.formatCount());
        }
        return QStringLiteral("Not loaded: %1").arg(QString::fromStdString(lib.lastError()));
    };
    auto* statusRow = new QHBoxLayout();
    auto* statusEdit = new QLineEdit(statusText(), engineGroup);
    statusEdit->setReadOnly(true);
    statusEdit->setFrame(false);
    statusEdit->setStyleSheet(QStringLiteral("QLineEdit { background: transparent; }"));
    statusEdit->setCursorPosition(0);
    statusEdit->setToolTip(statusEdit->text());
    auto* formatsBtn = new QPushButton(QStringLiteral("Supported formats…"), engineGroup);
    statusRow->addWidget(statusEdit, 1);
    statusRow->addWidget(formatsBtn);
    engineLayout->addRow(QStringLiteral("Status:"), statusRow);

    auto refreshStatus = [&]() {
        statusEdit->setText(statusText());
        statusEdit->setCursorPosition(0);
        statusEdit->setToolTip(statusEdit->text());
    };

    QObject::connect(browseBtn, &QPushButton::clicked, &dlg, [&]() {
        const QString chosen = QFileDialog::getOpenFileName(
            &dlg, QStringLiteral("Select 7z.so"), QStringLiteral("/usr/lib/7zip"),
            QStringLiteral("Shared libraries (*.so);;All files (*)"));
        if (!chosen.isEmpty()) {
            libEdit->setText(chosen);
        }
    });
    QObject::connect(reloadBtn, &QPushButton::clicked, &dlg, [&]() {
        lib.reload(libEdit->text().trimmed().toStdString());
        refreshStatus();
    });
    QObject::connect(formatsBtn, &QPushButton::clicked, &dlg, [&]() {
        showSupportedFormatsDialog(&dlg);
    });
    secRoot->addWidget(engineGroup);
    secRoot->addStretch(1);

    tabs->addTab(secTab, QStringLiteral("Encryption && Library"));

    root->addWidget(tabs, 1);

    // ========================================================================
    // Live RAM Estimator & Preset Wiring
    // ========================================================================
    bool applyingPreset = false;

    auto updateRamAndEnables = [&]() {
        const int lvl = levelCombo->currentData().toInt();
        const QString method = m7zCombo->currentText();
        const QString mLow = method.toLower();
        const bool isStore = (lvl == 0 || mLow == QStringLiteral("copy"));
        const bool supportsDict = !isStore && (mLow == QStringLiteral("lzma2") || mLow == QStringLiteral("lzma"));
        const bool supportsWord = !isStore && (mLow == QStringLiteral("lzma2") || mLow == QStringLiteral("lzma") ||
                                               mLow == QStringLiteral("deflate"));
        dictCombo->setEnabled(supportsDict);
        wordCombo->setEnabled(supportsWord);

        ramEdit->setText(estimateRamText(lvl, method, dictCombo->currentData().toString(), threadsSpin->value()));
        ramEdit->setCursorPosition(0);

        if (!applyingPreset) {
            presetCombo->blockSignals(true);
            presetCombo->setCurrentIndex(0);
            presetCombo->blockSignals(false);
        }
    };

    auto setComboByData = [](QComboBox* cb, const QVariant& val) {
        int idx = cb->findData(val);
        if (idx >= 0) cb->setCurrentIndex(idx);
    };

    QObject::connect(presetCombo, &QComboBox::currentIndexChanged, &dlg, [&]() {
        const QString key = presetCombo->currentData().toString();
        if (key == QStringLiteral("custom")) return;
        applyingPreset = true;
        if (key == QStringLiteral("balanced")) {
            setComboByData(levelCombo, 5);
            m7zCombo->setCurrentText(QStringLiteral("LZMA2"));
            setComboByData(dictCombo, QString());
            setComboByData(wordCombo, 0);
            setComboByData(solidCombo, QString());
            hcCheck->setChecked(true);
            filterCheck->setChecked(true);
        } else if (key == QStringLiteral("fast")) {
            setComboByData(levelCombo, 3);
            m7zCombo->setCurrentText(QStringLiteral("LZMA2"));
            setComboByData(dictCombo, QStringLiteral("16m"));
            setComboByData(wordCombo, 32);
            setComboByData(solidCombo, QStringLiteral("256m"));
            hcCheck->setChecked(true);
            filterCheck->setChecked(true);
        } else if (key == QStringLiteral("max")) {
            setComboByData(levelCombo, 9);
            m7zCombo->setCurrentText(QStringLiteral("LZMA2"));
            setComboByData(dictCombo, QStringLiteral("64m"));
            setComboByData(wordCombo, 64);
            setComboByData(solidCombo, QStringLiteral("4g"));
            hcCheck->setChecked(true);
            filterCheck->setChecked(true);
        } else if (key == QStringLiteral("update")) {
            setComboByData(levelCombo, 5);
            m7zCombo->setCurrentText(QStringLiteral("LZMA2"));
            setComboByData(dictCombo, QString());
            setComboByData(wordCombo, 0);
            setComboByData(solidCombo, QStringLiteral("off"));
            hcCheck->setChecked(true);
            filterCheck->setChecked(true);
        } else if (key == QStringLiteral("vault")) {
            setComboByData(levelCombo, 0);
            m7zCombo->setCurrentText(QStringLiteral("Copy"));
            setComboByData(dictCombo, QString());
            setComboByData(wordCombo, 0);
            setComboByData(solidCombo, QStringLiteral("off"));
            mheCheck->setChecked(true);
            hcCheck->setChecked(true);
            filterCheck->setChecked(false);
        }
        updateRamAndEnables();
        applyingPreset = false;
    });

    QObject::connect(levelCombo, &QComboBox::currentIndexChanged, &dlg, updateRamAndEnables);
    QObject::connect(m7zCombo, &QComboBox::currentTextChanged, &dlg, updateRamAndEnables);
    QObject::connect(dictCombo, &QComboBox::currentIndexChanged, &dlg, updateRamAndEnables);
    QObject::connect(wordCombo, &QComboBox::currentIndexChanged, &dlg, updateRamAndEnables);
    QObject::connect(solidCombo, &QComboBox::currentIndexChanged, &dlg, updateRamAndEnables);
    QObject::connect(threadsSpin, &QSpinBox::valueChanged, &dlg, updateRamAndEnables);
    QObject::connect(hcCheck, &QCheckBox::toggled, &dlg, updateRamAndEnables);
    QObject::connect(filterCheck, &QCheckBox::toggled, &dlg, updateRamAndEnables);

    applyingPreset = true;
    updateRamAndEnables();
    applyingPreset = false;

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    root->addWidget(buttons);

    if (dlg.exec() == QDialog::Accepted) {
        const std::string newLibPath = libEdit->text().trimmed().toStdString();
        const bool libChanged = (newLibPath != cfg.libraryPath);

        cfg.libraryPath = newLibPath;
        cfg.compressionLevel = levelCombo->currentData().toInt();
        cfg.method7z = m7zCombo->currentText().toStdString();
        cfg.dictSize = dictCombo->currentData().toString().toStdString();
        cfg.wordSize = wordCombo->currentData().toInt();
        cfg.solidBlockSize = solidCombo->currentData().toString().toStdString();
        cfg.methodZip = mzipCombo->currentText().toStdString();
        cfg.threads = threadsSpin->value();
        cfg.compressHeaders = hcCheck->isChecked();
        cfg.executableFilters = filterCheck->isChecked();
        cfg.preservePosixAttrs = posixCheck->isChecked();
        cfg.storeAllTimestamps = allTimesCheck->isChecked();
        cfg.followSymlinks = symlinkCombo->currentData().toBool();
        cfg.excludePatterns = excludeEdit->text().trimmed().toStdString();
        cfg.customParams = customEdit->text().trimmed().toStdString();
        cfg.encryptHeaders = mheCheck->isChecked();
        cfg.zipEncryption = zipEncCombo->currentText().toStdString();
        cfg.passwordCacheTtlSec = ttlSpin->value();
        cfg.rememberPasswordDefault = remDefaultCheck->isChecked();

        Settings::instance().save(cfg);
        if (libChanged) {
            lib.reload(cfg.libraryPath);
        }
    }
#else
    auto& lib = SevenZipLibrary::instance();
    lib.ensureLoaded();
    std::ostringstream oss;
    oss << "dc-7zip WCX plugin\n\n"
        << "Library: " << (lib.isLoaded() ? lib.loadedPath() : lib.lastError()) << "\n"
        << "Formats: " << lib.formatCount() << "\n"
        << "Config INI: " << Settings::instance().iniPath();
    PasswordCache::instance().showMessage(oss.str(), "dc-7zip", DC_MB_OK | DC_MB_ICONINFORMATION);
#endif
}
