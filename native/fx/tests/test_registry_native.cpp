#include <KisDocument.h>
#include <kis_image.h>
#include <kis_adjustment_layer.h>
#include <kis_paint_layer.h>
#include <QStandardPaths>
class TestDoc : public KisDocument {
  public:
    TestDoc() : KisDocument(false) {}
};
#include "tfm_gpu_budget.h"
#include <cmath>
#include "tfm_processing.h"
#include "tfm_guided_color_match.h"
#include <filter/kis_filter_registry.h>
#include <filter/kis_filter.h>
#include <KisGlobalResourcesInterface.h>
#include <KoResourcePaths.h>
#include <KoColorSpaceRegistry.h>
#include <kis_config_widget.h>
#include <kis_transaction.h>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QComboBox>
#include <QDoubleSpinBox>
#include "bloom_algorithm.h"
#include <QSaveFile>
#include <QEventLoop>
#include <iostream>
#include <memory>
#include <stdexcept>

void ensure(bool ok, const char *s) {
    if (!ok)
        throw std::runtime_error(s);
}
const QRect area(0, 0, 64, 64);
static KisPaintDeviceSP fixture(const KoColorSpace *cs) {
    KisPaintDeviceSP d = new KisPaintDevice(cs);
    auto *profile = KoColorSpaceRegistry::instance()->p709SRGBProfile();
    QImage q(area.size(), QImage::Format_ARGB32);
    q.fill(qRgb(128, 128, 128));
    d->convertFromQImage(q, profile, 0, 0);
    return d;
}
static QImage rgb(KisPaintDeviceSP d) {
    return d->convertToQImage(KoColorSpaceRegistry::instance()->p709SRGBProfile(), 0, 0, 64, 64)
        .convertToFormat(QImage::Format_ARGB32);
}
static std::string triple(const QImage &im) {
    auto c = im.pixelColor(32, 32);
    return std::to_string(c.red()) + "," + std::to_string(c.green()) + "," + std::to_string(c.blue());
}
int main(int argc, char **argv) try {
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    constexpr auto cap = 128ull * 1024 * 1024;
    ensure(tfm::fitsGpuBudget(cap, cap - 8, 4, 4) && !tfm::fitsGpuBudget(cap, cap - 7, 4, 4) &&
               !tfm::fitsGpuBudget(cap, UINT64_MAX, 4, 4),
           "GPU budget boundary");
    auto runtime = qEnvironmentVariable("TFM_KRITA_RUNTIME");
    app.addLibraryPath(runtime + "/lib");
    KoResourcePaths::addAssetDir("icc_profiles", runtime + "/share/color/icc/krita");
    const auto dir = QDir(qEnvironmentVariable("KLOCALAPPDATA"));
    ensure(!dir.path().isEmpty() && dir.dirName().startsWith("tfm-native-profile-") && dir.exists("resource"),
           "require isolated profile");
    ensure(dir.mkpath("resource/TFM"), "isolated test dir");
    const auto save = [&](const QByteArray &data) {
        QSaveFile f(dir.filePath("resource/TFM/settings.json"));
        ensure(f.open(QIODevice::WriteOnly), "settings");
        f.write(data);
        ensure(f.commit(), "commit");
    };
    const bool startupTest = qEnvironmentVariableIsSet("TFM_PROBE_SINGLE");
    save(startupTest ? "{\"enabled_filters\":[\"tfm_bloom\"]}" : "{}");
    auto *colors = KoColorSpaceRegistry::instance();
    auto *reg = KisFilterRegistry::instance();
    int count = 0;
    for (const auto &s : reg->keys())
        if (s.startsWith("tfm_"))
            ++count;
    std::cout << "Registered TFM filters from " << qgetenv("KRITA_PLUGIN_PATH").constData() << " = " << count
              << std::endl;
    auto filter = [&](const QString &name) {
        auto f = reg->value("tfm_" + name);
        ensure(bool(f), "missing installed filter");
        return f;
    };
    if (startupTest) {
        ensure(count == 1 && reg->contains("tfm_bloom"), "unexpected initial registry");
        return 0;
    }
    auto res = KisGlobalResourcesInterface::instance();
    {
        qputenv("TFM_BACKEND", "auto");
        tfm::reportBackend("tfm_bloom", "gpu", QString(), "fixture");
        qputenv("TFM_BACKEND", "gpu");
        tfm::reportBackend("tfm_bloom", "gpu", QString(), "fixture");
        QFile status(dir.filePath("resource/TFM/backend-status.json"));
        ensure(status.open(QIODevice::ReadOnly) &&
                   QJsonDocument::fromJson(status.readAll()).object().value("requested").toString() == "gpu",
               "stale requested backend after changing Auto to GPU");
    }
    auto temp = filter("color_temperature"), bloom = filter("bloom"), grain = filter("filmgrain"),
         streak = filter("anamorphic_flare"), guided = filter("guided_color_match");
    for (bool gpu : {false, true}) {
        qputenv("TFM_BACKEND", gpu ? "gpu" : "cpu");
        qputenv("TFM_VULKAN_DISABLE", gpu ? "0" : "1");
        for (const QString depth : {"U8", "U16", "F16", "F32"}) {
            auto *cs = colors->colorSpace("RGBA", depth, colors->p709SRGBProfile());
            ensure(cs && cs->colorDepthId().id() == depth, "color depth");
            for (int op = 0; op < 3; ++op) {
                auto f = op == 0 ? temp : bloom;
                auto c = f->defaultConfiguration(res);
                auto d = fixture(cs);
                c->setProperty("temperature", 3000.);
                c->setProperty("preserve_luminance", 1.);
                c->setProperty("blend", 1.);
                c->setProperty("diffusion", 1.0);
                c->setProperty("threshold", .9);
                c->setProperty("radius", 4.);
                c->setProperty("softness", 0.);
                c->setProperty("strength", 1.);
                c->setProperty("warmth", op == 2 ? 1. : 0.);
                auto before = rgb(d);
                {
                    KisTransaction tx(d);
                    f->processImpl(d, area, c, nullptr);
                    tx.end();
                }
                QFile file(dir.filePath("resource/TFM/backend-status.json"));
                ensure(file.open(QIODevice::ReadOnly), "no status");
                auto status = QJsonDocument::fromJson(file.readAll()).object();
                ensure(status["filter"].toString() == f->id(), "backend id");
                std::cout << depth.toStdString() << " "
                          << (op == 0   ? "3000K"
                              : op == 1 ? "warmth0"
                                        : "warmth1")
                          << " " << triple(before) << " -> " << triple(rgb(d)) << " "
                          << status["actual"].toString().toStdString() << " "
                          << status["reason"].toString().toStdString() << std::endl;
                auto expected = op == 0 ? "147,124,100" : op == 1 ? "128,128,128" : "128,117,87";
                ensure(triple(rgb(d)) == expected, "depth-dependent channels");
                if (depth == "U8" && op != 1) {
                    c->removeProperty("tfm_rgb_version");
                    auto old = fixture(cs);
                    f->processImpl(old, area, c, nullptr);
                    ensure(triple(rgb(old)) == (op == 0 ? "100,124,147" : "87,117,128"), "legacy channels");
                }
                ensure(status["actual"].toString() == (gpu ? "gpu" : "cpu"), "unexpected backend");
            }
        }
    }
    qputenv("TFM_BACKEND", "cpu");
    qputenv("TFM_VULKAN_DISABLE", "1");
    const auto *cs = colors->colorSpace("RGBA", "U8", colors->p709SRGBProfile());
    for (const QString preset : {"missing", "custom", "super_8"}) {
        auto d = fixture(cs);
        auto c = grain->defaultConfiguration(res);
        c->setProperty("amount", 0.);
        c->setProperty("size", 4.);
        c->setProperty("seed", 81);
        if (preset == "missing")
            c->removeProperty("preset");
        else
            c->setProperty("preset", preset);
        auto before = rgb(d);
        grain->processImpl(d, area, c, nullptr);
        auto after = rgb(d);
        int changed = 0;
        for (int x = 0; x < 64; ++x)
            for (int y = 0; y < 64; ++y)
                changed += before.pixel(x, y) != after.pixel(x, y);
        std::unique_ptr<KisConfigWidget> w(grain->createConfigurationWidget(nullptr, d, false));
        w->setConfiguration(c);
        auto round = w->configuration();
        if (preset != "super_8")
            ensure(!changed && round->getDouble("amount") == 0 && round->getDouble("size") == 4 &&
                       round->getInt("seed") == 81,
                   "manual grain overwritten");
        std::cout << "grain preset=" << preset.toStdString() << " amount=0 changed=" << changed
                  << "/4096 after widget amount=" << round->getDouble("amount")
                  << " size=" << round->getDouble("size") << " seed=" << round->getInt("seed") << std::endl;
    }
    {
        QImage test(128, 128, QImage::Format_ARGB32);
        test.fill(Qt::white);
        int checks = 0;
        ensure(tfm::bloom::diffuse(test, .4, 8, 1., 0., 0., false,
                                 [&] { return ++checks == 10; }).isNull(), "Bloom cancellation ignored");
        auto d = fixture(cs);
        std::unique_ptr<KisConfigWidget> w(bloom->createConfigurationWidget(nullptr, d, false));
        auto config = bloom->defaultConfiguration(res);
        w->setConfiguration(config);
        const auto preview = w->findChild<QComboBox *>();
        ensure(preview && preview->count() == 4, "Bloom quick preview missing");
        for (int mode : {1,2,3,0}) preview->setCurrentIndex(mode);
        ensure(w->configuration()->getDouble("strength") == config->getDouble("strength"), "Preview changed output");
        auto flare = filter("lens_flare");
        std::unique_ptr<KisConfigWidget> optics(flare->createConfigurationWidget(nullptr, d, false));
        auto lens = flare->defaultConfiguration(res);
        lens->setProperty("edge_falloff", .65);
        optics->setConfiguration(lens);
        ensure(optics->configuration()->getDouble("edge_falloff") == .65, "Lens falloff lost");
    }
    for (bool gpu : {false, true}) {
        qputenv("TFM_BACKEND", gpu ? "gpu" : "cpu");
        qputenv("TFM_VULKAN_DISABLE", gpu ? "0" : "1");
        for (const QString depth : {"U8", "F32"}) {
            auto d = fixture(colors->colorSpace("RGBA", depth, colors->p709SRGBProfile()));
            auto c = grain->defaultConfiguration(res);
            for (const char *key : {"grain_shadows","grain_midtones","grain_highlights"}) c->setProperty(key, 0.);
            const auto original = rgb(d);
            grain->processImpl(d, area, c, nullptr);
            ensure(rgb(d) == original, "Grain zero-weight bands changed pixels");
            c->setProperty("grain_midtones", 1.5);
            grain->processImpl(d, area, c, nullptr);
            ensure(rgb(d) != original, "Grain midtones ignored");
        }
    }
    qputenv("TFM_BACKEND","cpu");
    qputenv("TFM_VULKAN_DISABLE","1");
    std::cout << "Bloom preview/cancellation, lens falloff, CPU/GPU grain bands PASS" << std::endl;
    auto flareCase = [&](double x) {
        auto d = fixture(cs);
        auto c = streak->defaultConfiguration(res);
        c->setProperty("center_x", x);
        streak->processImpl(d, area, c, nullptr);
        return rgb(d);
    };
    ensure(flareCase(.25) != flareCase(.75), "anamorphic center ignored");
    {
        auto d = fixture(cs);
        auto c = guided->defaultConfiguration(res);
        tfm::guided::Lut lut;
        lut.valid = true;
        std::fill(lut.values.begin(), lut.values.end(), .25f);
        c->setProperty("guided_lut", qCompress(tfm::guided::encodeLut(lut)));
        c->setProperty("guided_lut_valid", true);
        std::unique_ptr<KisConfigWidget> w(guided->createConfigurationWidget(nullptr, d, false));
        w->setConfiguration(c);
        auto saved = w->configuration();
        auto out = guided->defaultConfiguration(res);
        out->fromXML(saved->toXML());
        auto d1 = fixture(cs), d2 = fixture(cs);
        guided->processImpl(d1, area, c, nullptr);
        guided->processImpl(d2, area, out, nullptr);
        ensure(triple(rgb(d1)) == "64,64,64" && rgb(d1) == rgb(d2), "LUT round trip");
        std::cout << "guided LUT only, LUT bytes=" << c->getProperty("guided_lut").toByteArray().size()
                  << " -> " << saved->getProperty("guided_lut").toByteArray().size()
                  << " rendered=" << triple(rgb(d1)) << " -> " << triple(rgb(d2)) << std::endl;
    }
    auto needed = bloom->neededRect(QRect(0, 0, 3840, 2160), bloom->defaultConfiguration(res), 0);
    std::cout << "Bloom 3840x2160 full frame required=" << needed.width() << "x" << needed.height()
              << " RGBA F32 MiB=" << double(needed.width()) * needed.height() * 16 / 1048576 << std::endl;
    for (bool gpu : {false, true}) {
        qputenv("TFM_BACKEND", gpu ? "gpu" : "cpu");
        qputenv("TFM_VULKAN_DISABLE", gpu ? "0" : "1");
        for (int i = 0; i < 2; ++i) {
            auto f = i == 0 ? guided : filter("vibrance");
            auto c = f->defaultConfiguration(res);
            tfm::guided::Lut lut;
            lut.valid = true;
            std::fill(lut.values.begin(), lut.values.end(), .25f);
            c->setProperty("guided_lut", qCompress(tfm::guided::encodeLut(lut)));
            c->setProperty("guided_lut_valid", true);
            c->setProperty("vibrance", 30.);
            KisPaintDeviceSP d =
                new KisPaintDevice(colors->colorSpace("RGBA", "F32", colors->p709SRGBProfile()));
            tfm::EncodedRgbaImage src{
                1, 1, i == 0 ? QVector<float>{1.5f, .5f, -.125f, 1.f} : QVector<float>{-.5f, .1f, .025f, 1.f}};
            QRect box(0, 0, 1, 1);
            ensure(tfm::writeEncodedImage(d, src, box), "F32 fixture");
            auto before = tfm::readEncodedImage(d, box).pixels;
            f->processImpl(d, box, c, nullptr);
            auto after = tfm::readEncodedImage(d, box).pixels;
            QFile file(dir.filePath("resource/TFM/backend-status.json"));
            ensure(file.open(QIODevice::ReadOnly), "status");
            auto status = QJsonDocument::fromJson(file.readAll()).object();
            ensure(status["filter"].toString() == f->id() &&
                       status["actual"].toString() == (gpu ? "gpu" : "cpu"),
                   "unexpected backend");
            const float expected[][3] = {{.75f, .25f, .125f}, {-.536187f, .16001f, .0753394f}};
            for (int channel = 0; channel < 3; ++channel)
                ensure(std::abs(after[channel] - expected[i][channel]) < .0001f, "HDR output");
            std::cout << "F32 " << f->id().toStdString() << " " << status["actual"].toString().toStdString()
                      << " " << before[0] << "," << before[1] << "," << before[2] << " -> " << after[0] << ","
                      << after[1] << "," << after[2] << std::endl;
        }
    }
    qputenv("TFM_BACKEND", "cpu");
    qputenv("TFM_VULKAN_DISABLE", "1");
    {
        TestDoc doc;
        doc.setFileBatchMode(true);
        KisImageSP image = new KisImage(nullptr, 64, 64, cs, "Fixture");
        doc.setCurrentImage(image);
        KisPaintLayerSP bottom = new KisPaintLayer(image, "Paint", 255, fixture(cs));
        image->addNode(bottom, image->root());
        auto config = guided->defaultConfiguration(res);
        tfm::guided::Lut lut;
        lut.valid = true;
        std::fill(lut.values.begin(), lut.values.end(), .25f);
        auto bytes = qCompress(tfm::guided::encodeLut(lut));
        config->setProperty("guided_lut", bytes);
        config->setProperty("guided_lut_valid", true);
        KisAdjustmentLayerSP layer =
            new KisAdjustmentLayer(image, "Guided", config->cloneWithResourcesSnapshot(), nullptr);
        image->addNode(layer, image->root(), bottom);
        auto manual = grain->defaultConfiguration(res);
        manual->removeProperty("preset");
        manual->setProperty("amount", 0.);
        manual->setProperty("seed", 81);
        auto old = temp->defaultConfiguration(res);
        old->removeProperty("tfm_rgb_version");
        old->setProperty("temperature", 3000.);
        for (const auto &settings : {manual, old}) {
            KisAdjustmentLayerSP child = new KisAdjustmentLayer(
                image, settings->name(), settings->cloneWithResourcesSnapshot(), nullptr);
            image->addNode(child, image->root(), layer);
        }
        image->waitForDone();
        QString path = QDir(argv[1]).filePath("guided.kra");
        std::cout << "saving " << path.toStdString() << std::endl;
        ensure(doc.exportDocumentSync(path, "application/x-krita"), "export");
        TestDoc load;
        load.setFileBatchMode(true);
        ensure(load.openPath(path), "open");
        load.image()->waitForDone();
        bool legacy = false, custom = false, lutLoaded = false;
        for (auto n = load.image()->root()->firstChild(); n; n = n->nextSibling()) {
            std::cout << n->name().toStdString() << " " << n->metaObject()->className() << std::endl;
            auto adj = dynamic_cast<KisAdjustmentLayer *>(n.data());
            if (!adj) continue;
            auto settings = adj->filter();
            if (settings->name() == guided->id())
                lutLoaded = settings->getProperty("guided_lut").toByteArray() == bytes;
            if (settings->name() == temp->id())
                legacy = tfm::legacyChannels(settings) && settings->getDouble("temperature") == 3000.;
            if (settings->name() == grain->id())
                custom = settings->getString("preset", "custom") == "custom" &&
                         settings->getDouble("amount") == 0. && settings->getInt("seed") == 81;
        }
        ensure(lutLoaded, "lost LUT");
        ensure(legacy, "lost pre-versioned color configuration");
        ensure(custom, "lost manual grain");
        std::cout << "KRA LUT restored " << bytes.size() << std::endl;
    }
    save("{\"enabled_filters\":[\"tfm_bloom\"]}");
    QEventLoop loop;
    QTimer::singleShot(1200, &loop, &QEventLoop::quit);
    loop.exec();
    ensure(reg->contains("tfm_bloom") && !reg->contains("tfm_filmgrain") &&
               !reg->contains("tfm_guided_color_match"),
           "live registry sync");
    std::cout << "after enabling only bloom for 1200ms: bloom=" << reg->contains("tfm_bloom")
              << " grain=" << reg->contains("tfm_filmgrain")
              << " registry=" << reg->contains("tfm_guided_color_match") << std::endl;
    return 0;
} catch (std::exception &e) {
    std::cerr << "Probe stopped: " << e.what() << std::endl;
    return 1;
}
