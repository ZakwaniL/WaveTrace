#include "updater.h"
#include "release.h"

#include <QJsonArray>
#include <QTemporaryDir>

namespace WaveUpdate {
namespace {
QJsonObject sample(const QString &tag) {
    const QString base = "https://github.com/ZakwaniL/WaveTrace/releases/";
    const QString name = "WaveTrace-" + tag + "-windows-x64-Setup.exe";
    const QJsonObject asset{
        {"name", name},
        {"state", "uploaded"},
        {"size", 3},
        {"digest", "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {"browser_download_url", base + "download/" + tag + "/" + name}};
    return {{"tag_name", tag},
            {"id", 42},
            {"url", "https://api.github.com/repos/ZakwaniL/WaveTrace/releases/42"},
            {"html_url", base + "tag/" + tag},
            {"draft", false},
            {"prerelease", false},
            {"assets", QJsonArray{asset}}};
}
} // namespace

// 离线测试只使用临时目录和不可执行的样本，不联网或启动安装器。
bool updaterSelfTest(QString &error) {
    const auto fail = [&](const QString &reason) {
        error = "updater: " + reason;
        return false;
    };
    Updater updater;
    updater.download(".");
    updater.cancel();
    updater.launchSetup();
    if (updater.state()["phase"] != "idle" || updater.state()["current"] != WaveTraceRelease::version ||
        !updater.setupPath().isEmpty())
        return fail("idle");

    Updater::Release parsed;
    const auto valid = sample("v10.12.3");
    if (!Updater::parseRelease(valid, parsed).isEmpty() || parsed.version != "10.12.3" ||
        parsed.url.fileName() != "WaveTrace-v10.12.3-windows-x64-Setup.exe" || parsed.size != 3)
        return fail("stable asset");
    QTemporaryDir tmp;
    QFile file(tmp.filePath("test.part"));
    if (!tmp.isValid() || !file.open(QIODevice::WriteOnly) || file.write("abc") != 3 || !file.flush())
        return fail("temporary fixture");
    file.close();
    QFile input(file.fileName());
    if (!Updater::verified(input, parsed))
        return fail("valid SHA-256");
    input.close();
    if (!file.open(QIODevice::WriteOnly) || file.write("abd") != 3 || !file.flush())
        return fail("altered fixture");
    file.close();
    if (Updater::verified(input, parsed))
        return fail("altered package");
    input.close();
    if (!file.resize(2) || Updater::verified(input, parsed))
        return fail("truncated package");
    input.close();

    // 模拟下载完成，验证校验通过后才以正式名称保存，且必须等待用户操作。
    updater.release = parsed;
    updater.destination = tmp.filePath(parsed.url.fileName());
    updater.staging = std::make_unique<QTemporaryDir>(tmp.filePath(".WaveTrace-XXXXXX"));
    if (!updater.staging->isValid())
        return fail("download staging");
    updater.partial.setFileName(updater.staging->filePath("setup.part"));
    if (!updater.partial.open(QIODevice::WriteOnly | QIODevice::NewOnly) || updater.partial.write("abc") != 3)
        return fail("staged download");
    updater.partial.close();
    updater.saveDownload();
    if (updater.state()["phase"] != "ready" || updater.setupPath() != updater.destination ||
        updater.staging || !QFile::exists(updater.destination))
        return fail("manual launch required");
    updater.setPhase("available", {});
    updater.download(tmp.path());
    if (updater.state()["phase"] != "ready" || updater.network)
        return fail("verified download reuse");
    QFile saved(updater.setupPath());
    if (!saved.open(QIODevice::WriteOnly | QIODevice::Truncate) || saved.write("xyz") != 3)
        return fail("tamper fixture");
    saved.close();
    updater.launchSetup();
    if (updater.state()["phase"] != "error" || !updater.setupPath().isEmpty() ||
        !updater.state()["message"].toString().contains("SHA-256"))
        return fail("recheck before launch");
    updater.setPhase("available", {});
    updater.download(tmp.path());
    if (updater.state()["phase"] != "available" || updater.network ||
        !saved.open(QIODevice::ReadOnly) || saved.readAll() != "xyz")
        return fail("preserve existing file");
    saved.close();

    for (const QString tag : {QString("v0.9.9"), QString("v") + WaveTraceRelease::version}) {
        if (!Updater::parseRelease(sample(tag), parsed).isEmpty() || !parsed.url.isEmpty() || parsed.size)
            return fail("no downgrade or reinstall");
    }
    const auto rejects = [&](const QJsonObject &json) {
        return !Updater::parseRelease(json, parsed).isEmpty() && parsed.url.isEmpty() &&
               parsed.sha256.isEmpty();
    };
    for (const auto tag : {"1.2.3", "v1.2", "v2.0.0-beta", "v01.2.3", "v1.2.3\n", "v1.2.3/extra"})
        if (!rejects(sample(tag)))
            return fail("invalid version");
    for (const auto key : {"draft", "prerelease", "html_url", "url"}) {
        auto invalid = valid;
        invalid[key] = true;
        if (!rejects(invalid))
            return fail("release metadata");
    }
    auto invalid = valid;
    invalid["html_url"] = "https://github.com/other/WaveTrace/releases/tag/v10.12.3";
    if (!rejects(invalid))
        return fail("foreign repository");
    const auto asset = valid["assets"].toArray().first().toObject();
    invalid["html_url"] = valid["html_url"];
    invalid["assets"] = QJsonArray{asset, asset};
    if (!rejects(invalid))
        return fail("duplicate assets");
    for (const auto key : {"name", "digest", "size", "browser_download_url", "state"}) {
        auto changed = asset;
        changed.remove(key);
        invalid["assets"] = QJsonArray{changed};
        if (!rejects(invalid))
            return fail("missing asset property");
    }
    auto changed = asset;
    changed["name"] = "WaveTrace-v10.12.3-windows-x64.exe";
    invalid["assets"] = QJsonArray{changed};
    if (!rejects(invalid))
        return fail("wrong installer name");
    changed = asset;
    changed["browser_download_url"] = "https://example.org/setup.exe";
    invalid["assets"] = QJsonArray{changed};
    if (!rejects(invalid))
        return fail("foreign download");
    changed = asset;
    changed["size"] = 1024 * 1024 * 1024;
    invalid["assets"] = QJsonArray{changed};
    if (!rejects(invalid))
        return fail("oversized package");

    if (!Updater::allowedRedirect(QUrl("https://release-assets.githubusercontent.com/package?sig=ok")))
        return fail("official asset");
    for (const auto url : {"http://release-assets.githubusercontent.com/a", "https://example.org/",
                           "https://objects.githubusercontent.com:8443/x",
                           "https://objects.githubusercontent.com.example.org/x",
                           "https://evil@objects.githubusercontent.com/x", "/relative"})
        if (Updater::allowedRedirect(QUrl(url)))
            return fail("unsafe redirect");
    return true;
}
} // namespace WaveUpdate
