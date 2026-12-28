#include <inkview.h>

#include <cstring>

#include "app.h"

namespace {
ic::Ui* ui = nullptr;
int handler(int type, int par1, int par2) {
    if (!ui) ui = new ic::Ui();
    return ui->onEvent(type, par1, par2);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && !std::strcmp(argv[1], "--check")) return 0;  // assets/inkcommander.sh asks if the libraries load
    ic::appLog("main %s", IC_VERSION);  // a missing log line means the program never started
    InkViewMain(handler);
    return 0;
}
