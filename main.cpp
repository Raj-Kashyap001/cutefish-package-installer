#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <regex>
#include <string>
#include <vector>

#include <cutefish-toolkit/ui/application.h>
#include <cutefish-toolkit/ui/window.h>
#include <cutefish-toolkit/ui/view.h>
#include <cutefish-toolkit/ui/layout.h>
#include <cutefish-toolkit/ui/label.h>
#include <cutefish-toolkit/ui/button.h>
#include <cutefish-toolkit/ui/check_box.h>
#include <cutefish-toolkit/ui/progress_bar.h>
#include <cutefish-toolkit/ui/file_chooser.h>
#include <cutefish-toolkit/ui/text_area.h>
#include <cutefish-toolkit/ui/image_view.h>
#include <cutefish-toolkit-base/base/process.h>

namespace fs = std::filesystem;
namespace cu = cutefish::ui;
namespace cb = cutefish::base;

static std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
}

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string extractDebIcon(const std::string& debPath) {
    std::string tmp = "/tmp/opencode/deb-extract";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string cmd = "dpkg-deb -x " + shellQuote(debPath) + " " + shellQuote(tmp);
    std::system(cmd.c_str());

    // Try to resolve icon name from any .desktop in package
    std::string iconName;
    for (auto& p : fs::recursive_directory_iterator(tmp, fs::directory_options::skip_permission_denied)) {
        if (!p.is_regular_file()) continue;
        if (p.path().extension() != ".desktop") continue;
        std::ifstream f(p.path());
        std::string line;
        while (std::getline(f, line)) {
            if (line.rfind("Icon=", 0) == 0) { iconName = trim(line.substr(5)); break; }
        }
        if (!iconName.empty()) break;
    }

    // Collect icon candidates
    std::vector<fs::path> candidates;
    for (auto& p : fs::recursive_directory_iterator(tmp, fs::directory_options::skip_permission_denied)) {
        if (!p.is_regular_file()) continue;
        std::string ext = p.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
        if (ext != ".png" && ext != ".svg" && ext != ".xpm") continue;
        if (!iconName.empty()) {
            std::string stem = p.path().stem().string();
            if (stem != iconName) continue;
        }
        candidates.push_back(p.path());
    }
    if (candidates.empty() && !iconName.empty()) {
        // fallback: any png
        for (auto& p : fs::recursive_directory_iterator(tmp, fs::directory_options::skip_permission_denied)) {
            if (!p.is_regular_file()) continue;
            std::string ext = p.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
            if (ext == ".png" || ext == ".svg" || ext == ".xpm") candidates.push_back(p.path());
        }
    }
    if (candidates.empty() && !iconName.empty()) {
        for (auto& base : {std::string("/usr/share/icons"), std::string("/usr/share/pixmaps")}) {
            if (!fs::exists(base)) continue;
            for (auto& p : fs::recursive_directory_iterator(base, fs::directory_options::skip_permission_denied)) {
                if (!p.is_regular_file()) continue;
                if (p.path().stem().string() != iconName) continue;
                std::string ext = p.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
                if (ext == ".png" || ext == ".svg" || ext == ".xpm") candidates.push_back(p.path());
            }
        }
    }
    if (candidates.empty()) return "";
    // pick largest file
    fs::path best = candidates[0];
    for (auto& c : candidates) {
        std::error_code ec;
        auto s1 = fs::file_size(c, ec); if (ec) s1 = 0;
        auto s2 = fs::file_size(best, ec); if (ec) s2 = 0;
        if (s1 > s2) best = c;
    }
    return best.string();
}

struct AppImageInfo {
    std::string name;
    std::string version;
    std::string iconPath;
};

static AppImageInfo extractAppImage(const std::string& appImagePath) {
    AppImageInfo info;
    std::string tmp = "/tmp/opencode/appimage-extract";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    // chmod +x
    std::error_code ec;
    fs::permissions(appImagePath, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                    fs::perm_options::add, ec);
    std::string cmd = "cd " + shellQuote(tmp) + " && " + shellQuote(appImagePath) + " --appimage-extract";
    std::system(cmd.c_str());

    fs::path root = fs::path(tmp) / "squashfs-root";
    if (!fs::exists(root)) return info;

    // parse .desktop
    for (auto& p : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied)) {
        if (!p.is_regular_file() || p.path().extension() != ".desktop") continue;
        std::ifstream f(p.path());
        std::string line;
        while (std::getline(f, line)) {
            if (line.rfind("Name=", 0) == 0 && info.name.empty()) info.name = trim(line.substr(5));
            if (line.rfind("X-AppImage-Version=", 0) == 0 && info.version.empty()) info.version = trim(line.substr(19));
            if (line.rfind("Icon=", 0) == 0 && info.iconPath.empty()) {
                std::string iconVal = trim(line.substr(5));
                if (fs::path(iconVal).is_absolute() && fs::exists(iconVal)) info.iconPath = iconVal;
                else {
                    std::vector<fs::path> matches;
                    for (auto& q : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied)) {
                        if (!q.is_regular_file()) continue;
                        std::string ext = q.path().extension().string();
                        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
                        if (ext != ".png" && ext != ".svg" && ext != ".xpm") continue;
                        if (q.path().stem().string() == iconVal) matches.push_back(q.path());
                    }
                    if (!matches.empty()) {
                        // prefer largest file
                        fs::path best = matches[0];
                        for (auto& m : matches) {
                            std::error_code ec;
                            auto s1 = fs::file_size(m, ec); if (ec) s1 = 0;
                            auto s2 = fs::file_size(best, ec); if (ec) s2 = 0;
                            if (s1 > s2) best = m;
                        }
                        info.iconPath = best.string();
                    }
                }
            }
        }
        break;
    }

    if (info.name.empty()) info.name = fs::path(appImagePath).stem().string();

    // fallback icon: .DirIcon or any image
    if (info.iconPath.empty()) {
        fs::path dirIcon = root / ".DirIcon";
        if (fs::exists(dirIcon)) info.iconPath = dirIcon.string();
        else {
            for (auto& p : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied)) {
                if (!p.is_regular_file()) continue;
                std::string ext = p.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
                if (ext == ".png" || ext == ".svg" || ext == ".xpm") { info.iconPath = p.path().string(); break; }
            }
        }
    }
    if (info.iconPath.empty()) {
        // default icon
        info.iconPath = "/usr/share/icons/Adwaita/scalable/mimetypes/application-x-executable.svg";
    }
    if (info.version.empty()) {
        std::string stem = fs::path(appImagePath).stem().string();
        std::regex re(R"((\d+\.\d+(?:\.\d+)?))");
        std::smatch m;
        if (std::regex_search(stem, m, re)) info.version = m.str(1);
    }
    if (info.version.empty()) info.version = "AppImage";
    return info;
}

static void cliHelp() {
    std::cout << "Usage: cutefish-package-installer [command] [args]\n";
    std::cout << "Commands:\n";
    std::cout << "  <file>                    Open GUI installer for a .deb or .AppImage\n";
    std::cout << "  install-appimage <file> [--remove-source]   Install an AppImage\n";
    std::cout << "  list-appimages            List installed AppImages\n";
    std::cout << "  remove-appimage <name>    Remove an installed AppImage\n";
    std::cout << "  update-appimages          Update installed AppImages via zsync\n";
    std::cout << "  --help, -h                Show this help\n";
}

static void listAppImages() {
    const char* home = std::getenv("HOME");
    std::string h = home ? home : "/tmp";
    fs::path appDir = fs::path(h) / ".local/share/applications";
    bool any = false;
    if (fs::exists(appDir)) {
        for (auto& e : fs::directory_iterator(appDir)) {
            if (!e.is_regular_file() || e.path().extension() != ".desktop") continue;
            std::ifstream f(e.path());
            std::string line, name, exec;
            while (std::getline(f, line)) {
                if (line.rfind("Name=", 0) == 0) name = trim(line.substr(5));
                if (line.rfind("Exec=", 0) == 0) exec = trim(line.substr(5));
            }
            if (name.empty()) name = e.path().stem().string();
            std::string lower = exec;
            std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
            if (lower.find(".appimage") == std::string::npos) continue;
            std::cout << name << "  (" << exec << ")" << std::endl;
            any = true;
        }
    }
    if (!any) std::cout << "No AppImages installed." << std::endl;
}

static void removeAppImage(const std::string& name) {
    const char* home = std::getenv("HOME");
    std::string h = home ? home : "/tmp";
    fs::path appDir = fs::path(h) / ".local/share/applications";
    fs::path foundDesktop;
    std::string execPath;
    std::string iconName;
    if (fs::exists(appDir)) {
        for (auto& e : fs::directory_iterator(appDir)) {
            if (!e.is_regular_file() || e.path().extension() != ".desktop") continue;
            std::ifstream f(e.path());
            std::string line, dname, dexec, dicon;
            while (std::getline(f, line)) {
                if (line.rfind("Name=", 0) == 0) dname = trim(line.substr(5));
                if (line.rfind("Exec=", 0) == 0) dexec = trim(line.substr(5));
                if (line.rfind("Icon=", 0) == 0) dicon = trim(line.substr(5));
            }
            if (dname.empty()) dname = e.path().stem().string();
            std::string lowerName = dname;
            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), ::tolower);
            std::string lowerInput = name;
            std::transform(lowerInput.begin(), lowerInput.end(), lowerInput.begin(), ::tolower);
            if (lowerName == lowerInput || e.path().stem().string() == name) {
                foundDesktop = e.path();
                execPath = dexec;
                iconName = dicon;
                break;
            }
        }
    }
    if (foundDesktop.empty()) {
        std::cout << "AppImage not found: " << name << std::endl;
        return;
    }
    if (!execPath.empty() && fs::exists(execPath)) {
        fs::remove(execPath);
        std::cout << "Removed " << execPath << std::endl;
    }
    fs::remove(foundDesktop);
    std::cout << "Removed " << foundDesktop << std::endl;
    if (!iconName.empty()) {
        if (fs::path(iconName).is_absolute() && fs::exists(iconName)) fs::remove(iconName);
        else {
            fs::path iconDir = fs::path(h) / ".local/share/icons";
            if (fs::exists(iconDir)) {
                for (auto& e : fs::directory_iterator(iconDir)) {
                    if (e.path().stem().string() == fs::path(foundDesktop).stem().string()) fs::remove(e.path());
                }
            }
        }
    }
}

static void installAppImageCLI(const std::string& path, bool removeSource = false) {
    if (!fs::exists(path)) { std::cerr << "File not found: " << path << "\n"; return; }
    fs::permissions(path, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add);
    auto info = extractAppImage(path);
    std::string name = info.name.empty() ? fs::path(path).stem().string() : info.name;
    const char* home = std::getenv("HOME");
    std::string h = home ? home : "/tmp";
    fs::path binDir = fs::path(h) / ".local/bin";
    fs::create_directories(binDir);
    fs::path dest = binDir / fs::path(path).filename();
    if (fs::exists(dest)) fs::remove(dest);
    fs::copy_file(path, dest, fs::copy_options::overwrite_existing);
    fs::permissions(dest, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add);

    std::string iconDest;
    if (info.iconPath.empty() || !fs::exists(info.iconPath)) info.iconPath = "/usr/share/icons/Adwaita/scalable/mimetypes/application-x-executable.svg";
    if (!info.iconPath.empty() && fs::exists(info.iconPath)) {
        fs::path iconDir = fs::path(h) / ".local/share/icons";
        fs::create_directories(iconDir);
        fs::path id = iconDir / (name + fs::path(info.iconPath).extension().string());
        fs::copy_file(info.iconPath, id, fs::copy_options::overwrite_existing);
        iconDest = id.string();
    }

    fs::path desktopDir = fs::path(h) / ".local/share/applications";
    fs::create_directories(desktopDir);
    std::string desktopName = name + ".desktop";
    for (char& c : desktopName) if (c == ' ') c = '-';
    std::ofstream ofs(desktopDir / desktopName);
    ofs << "[Desktop Entry]\n";
    ofs << "Type=Application\n";
    ofs << "Name=" << name << "\n";
    ofs << "Exec=" << dest.string() << "\n";
    if (!iconDest.empty()) ofs << "Icon=" << iconDest << "\n";
    ofs << "Terminal=false\n";
    ofs << "Categories=Utility;\n";
    ofs.close();
    if (removeSource) { std::error_code ec; fs::remove(path, ec); }
    std::cout << "Installed " << name << " to " << dest << "\n";
}

static std::string runCmd(const std::string& cmd) {
    std::string out;
    if (FILE* fp = popen(cmd.c_str(), "r")) {
        char buf[4096];
        while (fgets(buf, sizeof(buf), fp)) out += buf;
        pclose(fp);
    }
    return out;
}

static std::string sha256File(const std::string& path) {
    std::string out = runCmd("sha256sum " + shellQuote(path) + " 2>/dev/null | awk '{print $1}'");
    return trim(out);
}

static void updateAppImages() {
    const char* home = std::getenv("HOME");
    std::string h = home ? home : "/tmp";
    fs::path appDir = fs::path(h) / ".local/share/applications";
    if (!fs::exists(appDir)) { std::cout << "No AppImages installed." << std::endl; return; }
    bool any = false;
    for (auto& e : fs::directory_iterator(appDir)) {
        if (!e.is_regular_file() || e.path().extension() != ".desktop") continue;
        std::ifstream f(e.path());
        std::string line, name, exec, icon;
        while (std::getline(f, line)) {
            if (line.rfind("Name=", 0) == 0) name = trim(line.substr(5));
            if (line.rfind("Exec=", 0) == 0) exec = trim(line.substr(5));
            if (line.rfind("Icon=", 0) == 0) icon = trim(line.substr(5));
        }
        if (name.empty()) name = e.path().stem().string();
        std::string lower = exec;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        if (lower.find(".appimage") == std::string::npos) continue;
        if (!fs::exists(exec)) { std::cout << name << ": binary missing, skipping." << std::endl; continue; }
        any = true;

        // get update info
        std::string info = trim(runCmd(shellQuote(exec) + " --appimage-updateinformation 2>/dev/null"));
        if (info.empty() || info.find("gh-releases-zsync|") != 0) {
            std::cout << name << ": no zsync update info." << std::endl;
            continue;
        }
        // parse
        std::vector<std::string> parts;
        std::string cur;
        for (char c : info) {
            if (c == '|') { parts.push_back(cur); cur.clear(); }
            else cur += c;
        }
        if (!cur.empty()) parts.push_back(cur);
        if (parts.size() < 5) { std::cout << name << ": invalid update info." << std::endl; continue; }
        std::string owner = parts[1];
        std::string repo = parts[2];
        std::string pattern = parts[4];

        // find matching zsync asset via GitHub API
        std::string pyCmd = "curl -sL \"https://api.github.com/repos/" + owner + "/" + repo + "/releases/latest\" | python3 -c \""
            "import sys,json,fnmatch; d=json.load(sys.stdin); assets=d.get('assets',[]); pat='" + pattern + "'; "
            "zs=[a['browser_download_url'] for a in assets if fnmatch.fnmatch(a['name'], pat)]; "
            "print(zs[0] if zs else '')\"";
        std::string zsyncUrl = trim(runCmd(pyCmd));
        if (zsyncUrl.empty()) { std::cout << name << ": no matching zsync asset." << std::endl; continue; }

        // download zsync control file
        fs::path tmpDir = fs::temp_directory_path() / "appimage-update";
        fs::remove_all(tmpDir);
        fs::create_directories(tmpDir);
        fs::path controlPath = tmpDir / "control.zsync";
        runCmd("curl -sL " + shellQuote(zsyncUrl) + " -o " + shellQuote(controlPath.string()));

        // parse target filename from control
        std::string filename;
        std::ifstream cf(controlPath);
        std::string cline;
        while (std::getline(cf, cline)) {
            if (cline.rfind("Filename:", 0) == 0) { filename = trim(cline.substr(9)); break; }
        }
        if (filename.empty()) { std::cout << name << ": could not parse target filename." << std::endl; continue; }

        fs::path binDir = fs::path(exec).parent_path();
        fs::path newBinary = binDir / filename;
        std::string oldHash = sha256File(exec);

        // run zsync
        std::string zcmd = "zsync -q -k " + shellQuote(controlPath.string()) + " -i " + shellQuote(exec) + " -o " + shellQuote(newBinary.string()) + " " + shellQuote(controlPath.string());
        runCmd(zcmd);
        if (!fs::exists(newBinary)) { std::cout << name << ": update failed." << std::endl; continue; }
        fs::permissions(newBinary, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add);
        std::string newHash = sha256File(newBinary.string());
        if (newHash == oldHash) {
            std::cout << name << ": already up to date." << std::endl;
            if (newBinary != exec) fs::remove(newBinary);
            continue;
        }
        // replace old binary if needed
        if (newBinary != exec) {
            if (fs::exists(exec)) fs::remove(exec);
        }
        // update desktop entry Exec
        std::ifstream in(e.path());
        std::vector<std::string> lines;
        std::string l;
        while (std::getline(in, l)) {
            if (l.rfind("Exec=", 0) == 0) l = "Exec=" + newBinary.string();
            lines.push_back(l);
        }
        in.close();
        std::ofstream out(e.path(), std::ios::trunc);
        for (auto& ln : lines) out << ln << "\n";
        out.close();
        std::cout << name << ": updated to " << filename << std::endl;
    }
    if (!any) std::cout << "No AppImages installed." << std::endl;
}

int main(int argc, char** argv)
{
    if (argc == 1) { cliHelp(); return 0; }
    std::string first = argv[1];
    if (first == "--help" || first == "-h" || first == "help") { cliHelp(); return 0; }
    if (first == "list-appimages") { listAppImages(); return 0; }
    if (first == "remove-appimage") {
        if (argc < 3) { cliHelp(); return 1; }
        removeAppImage(argv[2]); return 0;
    }
    if (first == "update-appimages") {
        updateAppImages(); return 0;
    }
    if (first == "install-appimage") {
        if (argc < 3) { cliHelp(); return 1; }
        bool removeSource = (argc >= 4 && std::string(argv[3]) == "--remove-source");
        installAppImageCLI(argv[2], removeSource); return 0;
    }
    // unknown command or file path: if file exists, continue to GUI; else help
    if (!fs::exists(first)) { cliHelp(); return 1; }

    cu::Application app(argc, argv);
    app.setApplicationId("cutefish-package-installer");

    auto window = std::make_unique<cu::Window>();
    window->setTitle("Package Installer");
    window->resize({380, 240});
    window->setMinimumSize({380, 240});
    window->setMaximumSize({380, 240});

    auto root = std::make_unique<cu::Column>();
    root->setMargins(cu::Margins::all(16));
    root->setSpacing(6);
    // centering handled by default layout

    auto headerRow = std::make_unique<cu::Row>();
    headerRow->setSpacing(14);
    cu::LayoutHints hrh;
    hrh.horizontalAlignment = cu::Alignment::Center;
    headerRow->setLayoutHints(hrh);

    auto iconView = new cu::ImageView();
    iconView->setSourceSize({80, 80});
    cu::LayoutHints ih;
    ih.preferredWidth = 80;
    ih.preferredHeight = 80;
    iconView->setLayoutHints(ih);
    headerRow->addChild(std::unique_ptr<cu::ImageView>(iconView));

    auto textCol = std::make_unique<cu::Column>();
    textCol->setSpacing(4);

    auto nameLabel = new cu::Label("Package");
    nameLabel->setFontSize(18);
    nameLabel->setWeight(700);
    nameLabel->setTextAlignment(cu::Label::TextAlignment::Left);
    textCol->addChild(std::unique_ptr<cu::Label>(nameLabel));

    auto versionLabel = new cu::Label("");
    versionLabel->setFontSize(12);
    versionLabel->setTextAlignment(cu::Label::TextAlignment::Left);
    textCol->addChild(std::unique_ptr<cu::Label>(versionLabel));

    headerRow->addChild(std::move(textCol));
    root->addStretch();
    root->addChild(std::move(headerRow));

    auto statusLabel = new cu::Label("Ready to install");
    statusLabel->setFontSize(12);
    statusLabel->setTextAlignment(cu::Label::TextAlignment::Center);
    cu::LayoutHints sh; sh.horizontalAlignment = cu::Alignment::Center;
    statusLabel->setLayoutHints(sh);
    root->addChild(std::unique_ptr<cu::Label>(statusLabel));

    auto removeSourceCheck = new cu::CheckBox("Remove source after install");
    removeSourceCheck->setChecked(true);
    cu::LayoutHints rsh; rsh.horizontalAlignment = cu::Alignment::Center;
    removeSourceCheck->setLayoutHints(rsh);
    root->addChild(std::unique_ptr<cu::CheckBox>(removeSourceCheck));

    auto progress = new cu::ProgressBar();
    progress->setIndeterminate(false);
    progress->setValue(0);
    progress->setVisible(false);
    cu::LayoutHints ph;
    ph.preferredWidth = 300;
    ph.preferredHeight = 6;
    ph.horizontalAlignment = cu::Alignment::Center;
    progress->setLayoutHints(ph);
    root->addChild(std::unique_ptr<cu::ProgressBar>(progress));

    root->addStretch();

    auto btnRow = std::make_unique<cu::Row>();
    btnRow->setSpacing(12);
    cu::LayoutHints brh;
    brh.horizontalAlignment = cu::Alignment::Center;
    btnRow->setLayoutHints(brh);
    // centering handled by default layout

    auto cancelBtn = new cu::Button("Cancel");
    btnRow->addChild(std::unique_ptr<cu::Button>(cancelBtn));

    auto installBtn = new cu::Button("Install");
    btnRow->addChild(std::unique_ptr<cu::Button>(installBtn));

    auto doneBtn = new cu::Button("Done");
    doneBtn->setVisible(false);
    btnRow->addChild(std::unique_ptr<cu::Button>(doneBtn));

    auto logsBtn = new cu::Button("Logs");
    logsBtn->setVisible(false);
    btnRow->addChild(std::unique_ptr<cu::Button>(logsBtn));

    root->addChild(std::move(btnRow));

    auto logArea = new cu::TextArea();
    logArea->setReadOnly(true);
    logArea->setWrapMode(cu::TextArea::WrapMode::WrapAnywhere);
    logArea->setVisible(false);
    cu::LayoutHints lhh;
    lhh.preferredWidth = 360;
    lhh.preferredHeight = 120;
    logArea->setLayoutHints(lhh);
    root->addChild(std::unique_ptr<cu::TextArea>(logArea));

    window->setContentView(std::move(root));

    // state
    std::string packagePath;
    std::string packageType;
    std::string packageName;
    std::string packageVersion;
    std::string packageIcon;
    std::string installedVersion;
    std::string logText;
    bool installing = false;

    std::unique_ptr<cb::Process> process;
    std::unique_ptr<cb::Process> inspectProcess;

    auto appendLog = [&](const std::string& t) {
        if (!logText.empty() && logText.back() != '\n') logText += "\n";
        logText += t;
        logArea->setText(logText);
    };

    auto showLogs = [&]() {
        logArea->setVisible(true);
        logArea->setText(logText);
    };

    auto resetUI = [&]() {
        iconView->setSource("");
        nameLabel->setText("Package");
        versionLabel->setText("");
        statusLabel->setText("Ready to install");
        progress->setVisible(false);
        progress->setValue(0);
        installBtn->setVisible(true);
        installBtn->setEnabled(false);
        cancelBtn->setVisible(true);
        doneBtn->setVisible(false);
        logsBtn->setVisible(false);
        logArea->setVisible(false);
        logText.clear();
    };

    auto loadDeb = [&](const std::string& path) {
        packagePath = path;
        packageType = "deb";
        packageIcon = extractDebIcon(path);
        if (packageIcon.empty()) packageIcon = "/usr/share/icons/Adwaita/scalable/mimetypes/package-x-generic.svg";
        if (!packageIcon.empty()) iconView->setSource(packageIcon);

        // metadata
        inspectProcess = std::make_unique<cb::Process>(&app.loop());
        cb::Process& p = *inspectProcess;
        p.onFinished = [&](int code, bool crashed) {
            std::string out = p.standardOutput();
            packageName.clear(); packageVersion.clear();
            std::string cur;
            for (char c : out) {
                if (c == '\n') {
                    auto pos = cur.find(':');
                    if (pos != std::string::npos) {
                        std::string field = cur.substr(0, pos);
                        std::string val = trim(cur.substr(pos + 1));
                        if (field == "Package") packageName = val;
                        else if (field == "Version") packageVersion = val;
                    }
                    cur.clear();
                } else cur += c;
            }
            if (!cur.empty()) {
                auto pos = cur.find(':');
                if (pos != std::string::npos) {
                    std::string field = cur.substr(0, pos);
                    std::string val = trim(cur.substr(pos + 1));
                    if (field == "Package") packageName = val;
                    else if (field == "Version") packageVersion = val;
                }
            }
            if (packageName.empty()) packageName = fs::path(path).stem().string();
            nameLabel->setText(packageName);
            versionLabel->setText(packageVersion);

            // check installed version
            installedVersion.clear();
            std::string qcmd = "dpkg-query -W -f='${Version}' " + shellQuote(packageName) + " 2>/dev/null";
            if (FILE* fp = popen(qcmd.c_str(), "r")) {
                char buf[256];
                while (fgets(buf, sizeof(buf), fp)) installedVersion += buf;
                pclose(fp);
                installedVersion = trim(installedVersion);
            }

            std::string btnText = "Install";
            if (!installedVersion.empty()) {
                std::string eqCmd = "dpkg --compare-versions " + shellQuote(packageVersion) + " eq " + shellQuote(installedVersion);
                if (std::system(eqCmd.c_str()) == 0) btnText = "Reinstall";
                else {
                    std::string gtCmd = "dpkg --compare-versions " + shellQuote(packageVersion) + " gt " + shellQuote(installedVersion);
                    if (std::system(gtCmd.c_str()) == 0) btnText = "Update";
                }
            }
            installBtn->setText(btnText);
            if (installedVersion.empty()) statusLabel->setText("Ready to install");
            else if (btnText == "Reinstall") statusLabel->setText("This app is already installed");
            else if (btnText == "Update") statusLabel->setText("Update available");
            else statusLabel->setText("Ready to install");

            installBtn->setEnabled(true);
            inspectProcess.reset();
        };
        p.start("dpkg-deb", {"-f", path, "Package", "Version"});
        // run synchronously to get metadata before UI? Process async; but okay.
    };

    auto loadAppImage = [&](const std::string& path) {
        packagePath = path;
        packageType = "appimage";
        auto info = extractAppImage(path);
        packageName = info.name.empty() ? fs::path(path).stem().string() : info.name;
        packageVersion = info.version.empty() ? "AppImage" : info.version;
        packageIcon = info.iconPath;
        if (packageIcon.empty()) packageIcon = "/usr/share/icons/Adwaita/scalable/mimetypes/application-x-executable.svg";
        if (!packageIcon.empty()) iconView->setSource(packageIcon);
        nameLabel->setText(packageName);
        versionLabel->setText(packageVersion);
        // if already installed (by app name), offer reinstall
        std::string home = getenv("HOME") ? getenv("HOME") : "/tmp";
        fs::path dest = fs::path(home) / ".local/bin" / fs::path(path).filename();
        bool already = fs::exists(dest);
        if (!already) {
            fs::path appDir = fs::path(home) / ".local/share/applications";
            if (fs::exists(appDir)) {
                for (auto& e : fs::directory_iterator(appDir)) {
                    if (!e.is_regular_file() || e.path().extension() != ".desktop") continue;
                    std::ifstream f(e.path());
                    std::string line, dname;
                    while (std::getline(f, line)) if (line.rfind("Name=",0)==0) dname = trim(line.substr(5));
                    if (dname == packageName) { already = true; break; }
                }
            }
        }
        if (already) installBtn->setText("Reinstall");
        else installBtn->setText("Install");
        if (already) statusLabel->setText("This app is already installed");
        else statusLabel->setText("Ready to install");
        installBtn->setEnabled(true);
    };

    auto loadPackage = [&](const std::string& path) {
        resetUI();
        std::string ext = fs::path(path).extension().string();
        std::string lower = ext;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        if (lower == ".deb") loadDeb(path);
        else if (lower == ".appimage") loadAppImage(path);
        else {
            statusLabel->setText("Unsupported file");
            installBtn->setEnabled(false);
        }
    };

    // file chooser
    auto chooseFile = [&]() {
        auto chooser = std::make_unique<cu::FileChooser>(window.get());
        chooser->setMode(cu::FileChooser::Mode::OpenFile);
        chooser->setTitle("Select package");
        cu::FileChooser::Filter f;
        f.name = "Packages";
        f.patterns = {"*.deb", "*.AppImage", "*.appimage"};
        chooser->setFilters({f});
        std::unique_ptr<cu::FileChooser> fc = std::move(chooser);
        fc->onAccepted = [&, fcPtr = fc.get()](const std::vector<std::string>& paths, const std::string&) {
            if (!paths.empty()) loadPackage(paths[0]);
        };
        // keep fc alive until callback; store in a static-ish shared
        // We'll leak-ish by release; callbacks happen before? Use a shared_ptr wrapper.
        fc.release();
        // reopen with proper lifetime is complex; instead use a raw pointer and delete on accepted
    };

    // Simpler: implement file chooser with raw pointer and manual delete
    // Redefine chooseFile properly:
    // (The above is placeholder; replace below)
    
    // We'll handle file chooser inline in button:
    cancelBtn->onClicked = [&]() { app.quit(); };

    installBtn->onClicked = [&]() {
        if (installing || packagePath.empty()) return;
        installing = true;
        installBtn->setEnabled(false);
        cancelBtn->setEnabled(false);
        progress->setVisible(true);
        progress->setIndeterminate(true);
        statusLabel->setText("Installing…");
        logText.clear();

        if (packageType == "deb") {
            process = std::make_unique<cb::Process>(&app.loop());
            process->onStandardOutput = [&](std::string_view v) { appendLog(std::string(v)); };
            process->onStandardError = [&](std::string_view v) { appendLog(std::string(v)); };
            process->onFinished = [&](int code, bool crashed) {
                installing = false;
                progress->setIndeterminate(false);
                if (crashed || code != 0) {
                    statusLabel->setText("Installation failed");
                    progress->setValue(0);
                    installBtn->setVisible(false);
                    cancelBtn->setVisible(true);
                    logsBtn->setVisible(true);
                } else {
                    statusLabel->setText("Installed successfully");
                    progress->setValue(1);
                    installBtn->setVisible(false);
                    cancelBtn->setVisible(false);
                    logsBtn->setVisible(false);
                    doneBtn->setVisible(true);
                }
                cancelBtn->setEnabled(true);
                process.reset();
            };
            process->start("pkexec", {"apt-get", "install", "-y", packagePath});
        } else if (packageType == "appimage") {
            try {
                // chmod +x source
                fs::permissions(packagePath, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                                fs::perm_options::add);
                std::string home = getenv("HOME") ? getenv("HOME") : "/tmp";
                fs::path binDir = fs::path(home) / ".local/bin";
                fs::create_directories(binDir);
                fs::path dest = binDir / fs::path(packagePath).filename();
                if (fs::exists(dest)) fs::remove(dest);
                fs::copy_file(packagePath, dest, fs::copy_options::overwrite_existing);
                fs::permissions(dest, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                                fs::perm_options::add);

                // copy icon
                std::string iconDest;
                if (!packageIcon.empty() && fs::exists(packageIcon)) {
                    fs::path iconDir = fs::path(home) / ".local/share/icons";
                    fs::create_directories(iconDir);
                    fs::path id = iconDir / (packageName + fs::path(packageIcon).extension().string());
                    fs::copy_file(packageIcon, id, fs::copy_options::overwrite_existing);
                    iconDest = id.string();
                }

                // desktop entry
                fs::path desktopDir = fs::path(home) / ".local/share/applications";
                fs::create_directories(desktopDir);
                std::string desktopName = packageName + ".desktop";
                for (char& c : desktopName) if (c == ' ') c = '-';
                std::ofstream ofs(desktopDir / desktopName);
                ofs << "[Desktop Entry]\n";
                ofs << "Type=Application\n";
                ofs << "Name=" << packageName << "\n";
                ofs << "Exec=" << dest.string() << "\n";
                if (!iconDest.empty()) ofs << "Icon=" << iconDest << "\n";
                ofs << "Terminal=false\n";
                ofs << "Categories=Utility;\n";
                ofs.close();

                statusLabel->setText("Installed successfully");
                progress->setIndeterminate(false);
                progress->setValue(1);
                installBtn->setVisible(false);
                cancelBtn->setVisible(false);
                logsBtn->setVisible(false);
                doneBtn->setVisible(true);
            } catch (const std::exception& e) {
                statusLabel->setText("Installation failed");
                appendLog(e.what());
                progress->setIndeterminate(false);
                progress->setValue(0);
                installBtn->setVisible(false);
                logsBtn->setVisible(true);
                cancelBtn->setVisible(true);
            }
            installing = false;
            cancelBtn->setEnabled(true);
        }
    };

    doneBtn->onClicked = [&]() { app.quit(); };
    logsBtn->onClicked = [&]() { showLogs(); };

    // file chooser button? We need a way to choose file if no arg. Add a small "Open" via cancel? 
    // We'll reuse cancelBtn? No. Add choose button only when no package? Minimal: if no file arg, show install disabled and a Choose button.
    // To keep minimal, add a choose button to initial row but hide after load? User wants only install and cancel. 
    // We'll add chooseBtn initially visible only if no arg; hide once loaded.
    auto chooseBtn = new cu::Button("Choose");
    // insert before install? We'll append to btnRow dynamically is hard. Instead place chooseBtn in row before install by recreating? 
    // Simpler: add chooseBtn to btnRow now before installBtn.
    // But btnRow already built. Let's instead handle: if no arg, enable a "Choose" button shown alongside.
    // We'll create chooseBtn and add to btnRow before installBtn by rebuilding row is not possible after contentView set.
    // So: add chooseBtn now.
    // (We'll modify: insert chooseBtn into btnRow before installBtn)
    
    // Since btnRow already added to root, we can't easily insert. Instead, use installBtn as choose when no package? 
    // Approach: if no package path, installBtn text "Choose" and opens file chooser; after load, text "Install".
    // Implement that.

    installBtn->setText(packagePath.empty() ? "Choose" : "Install");
    installBtn->setEnabled(true);
    installBtn->onClicked = [&, installBtn]( ) {
        if (packagePath.empty()) {
            // open file chooser
            auto chooser = std::make_unique<cu::FileChooser>(window.get());
            chooser->setMode(cu::FileChooser::Mode::OpenFile);
            chooser->setTitle("Select package");
            cu::FileChooser::Filter f;
            f.name = "Packages";
            f.patterns = {"*.deb", "*.AppImage", "*.appimage"};
            chooser->setFilters({f});
            cu::FileChooser* raw = chooser.get();
            chooser->onAccepted = [&, raw](const std::vector<std::string>& paths, const std::string&) {
                if (!paths.empty()) loadPackage(paths[0]);
                installBtn->setText("Install");
                delete raw;
            };
            chooser->onRejected = [raw]() { delete raw; };
            chooser.release()->open();
            return;
        }
        // otherwise install (call original install handler)
        // We'll duplicate by invoking a lambda? Instead, make a separate installHandler.
    };

    // To avoid complexity, restructure: create installHandler lambda and call from installBtn.
    // But installBtn.onClicked already set; we can't easily. Let's instead keep a separate function pointer.
    // We'll just call the install code via a lambda stored.
    // Redefine: We'll replace installBtn.onClicked fully here with combined logic:
    
    // Combined handler:
    auto doInstall = [&]() {
        if (installing || packagePath.empty()) return;
        installing = true;
        installBtn->setEnabled(false);
        cancelBtn->setEnabled(false);
        progress->setVisible(true);
        progress->setIndeterminate(true);
        statusLabel->setText("Installing…");
        logText.clear();

        if (packageType == "deb") {
            process = std::make_unique<cb::Process>(&app.loop());
            process->onStandardOutput = [&](std::string_view v) { appendLog(std::string(v)); };
            process->onStandardError = [&](std::string_view v) { appendLog(std::string(v)); };
            process->onFinished = [&](int code, bool crashed) {
                installing = false;
                progress->setIndeterminate(false);
                if (crashed || code != 0) {
                    statusLabel->setText("Installation failed");
                    progress->setValue(0);
                    installBtn->setVisible(false);
                    logsBtn->setVisible(true);
                } else {
                    statusLabel->setText("Installed successfully");
                    progress->setValue(1);
                    installBtn->setVisible(false);
                    cancelBtn->setVisible(false);
                    logsBtn->setVisible(false);
                    doneBtn->setVisible(true);
                    if (removeSourceCheck->isChecked()) { std::error_code ec; fs::remove(packagePath, ec); }
                }
                cancelBtn->setEnabled(true);
                process.reset();
            };
            bool reinstall = false;
            if (!installedVersion.empty()) {
                std::string eqCmd = "dpkg --compare-versions " + shellQuote(packageVersion) + " eq " + shellQuote(installedVersion);
                if (std::system(eqCmd.c_str()) == 0) reinstall = true;
            }
            if (reinstall)
                process->start("pkexec", {"apt-get", "install", "--reinstall", "-y", packagePath});
            else
                process->start("pkexec", {"apt-get", "install", "-y", packagePath});
        } else if (packageType == "appimage") {
            try {
                fs::permissions(packagePath, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                                fs::perm_options::add);
                std::string home = getenv("HOME") ? getenv("HOME") : "/tmp";
                fs::path binDir = fs::path(home) / ".local/bin";
                fs::create_directories(binDir);
                fs::path dest = binDir / fs::path(packagePath).filename();
                if (fs::exists(dest)) fs::remove(dest);
                fs::copy_file(packagePath, dest, fs::copy_options::overwrite_existing);
                fs::permissions(dest, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                                fs::perm_options::add);

                std::string iconDest;
                if (!packageIcon.empty() && fs::exists(packageIcon)) {
                    fs::path iconDir = fs::path(home) / ".local/share/icons";
                    fs::create_directories(iconDir);
                    fs::path id = iconDir / (packageName + fs::path(packageIcon).extension().string());
                    fs::copy_file(packageIcon, id, fs::copy_options::overwrite_existing);
                    iconDest = id.string();
                }

                fs::path desktopDir = fs::path(home) / ".local/share/applications";
                fs::create_directories(desktopDir);
                std::string desktopName = packageName + ".desktop";
                for (char& c : desktopName) if (c == ' ') c = '-';
                std::ofstream ofs(desktopDir / desktopName);
                ofs << "[Desktop Entry]\n";
                ofs << "Type=Application\n";
                ofs << "Name=" << packageName << "\n";
                ofs << "Exec=" << dest.string() << "\n";
                if (!iconDest.empty()) ofs << "Icon=" << iconDest << "\n";
                ofs << "Terminal=false\n";
                ofs << "Categories=Utility;\n";
                ofs.close();

                statusLabel->setText("Installed successfully");
                progress->setIndeterminate(false);
                progress->setValue(1);
                installBtn->setVisible(false);
                cancelBtn->setVisible(false);
                logsBtn->setVisible(false);
                doneBtn->setVisible(true);
                if (removeSourceCheck->isChecked()) { std::error_code ec; fs::remove(packagePath, ec); }
            } catch (const std::exception& e) {
                statusLabel->setText("Installation failed");
                appendLog(e.what());
                progress->setIndeterminate(false);
                progress->setValue(0);
                installBtn->setVisible(false);
                logsBtn->setVisible(true);
                cancelBtn->setVisible(true);
            }
            installing = false;
            cancelBtn->setEnabled(true);
        }
    };

    installBtn->onClicked = [&, chooseBtn]() {
        if (packagePath.empty()) {
            auto chooser = std::make_unique<cu::FileChooser>(window.get());
            chooser->setMode(cu::FileChooser::Mode::OpenFile);
            chooser->setTitle("Select package");
            cu::FileChooser::Filter f;
            f.name = "Packages";
            f.patterns = {"*.deb", "*.AppImage", "*.appimage"};
            chooser->setFilters({f});
            cu::FileChooser* raw = chooser.get();
            chooser->onAccepted = [&, raw](const std::vector<std::string>& paths, const std::string&) {
                if (!paths.empty()) loadPackage(paths[0]);
                installBtn->setText("Install");
                delete raw;
            };
            chooser->onRejected = [raw]() { delete raw; };
            chooser.release()->open();
        } else {
            doInstall();
        }
    };

    // If file arg provided, load it
    const auto& args = app.arguments();
    for (const auto& a : args) {
        if (a == argv[0]) continue;
        if (!fs::exists(a)) continue;
        std::string ext = fs::path(a).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
        if (ext == ".deb" || ext == ".appimage") { loadPackage(a); break; }
    }
    if (packagePath.empty()) {
        installBtn->setText("Choose");
    }
    // keep Reinstall/Update/Install text set by loadPackage

    window->show();
    return app.run();
}
