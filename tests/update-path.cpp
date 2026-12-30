// Which release each installed version is told about. Built twice by
// scripts/test-native-launcher.sh: with this version's comparison and with
// the one shipped in 0.7.5, which installed copies keep running.
#include UPDATE_CHECK
#include <cstdio>
#include <string>
using namespace hardrpg;
static int failed = 0;
static std::string release(const char *tag, bool prerelease) {
  return std::string("{\"draft\":false,\"prerelease\":") + (prerelease ? "true" : "false") + ",\"tag_name\":\"" + tag +
         "\",\"name\":\"HardRPG\",\"body\":\"\",\"html_url\":\"https://github.com/Asukate/mkxp-z-vita/releases/tag/" + tag + "\"}";
}
static void offered(const char *installed, const std::string &list, const char *expected) {
  // The order GitHub lists releases in must not matter.
  auto got = newerRelease("[" + list + "]", installed).tag;
  if (got == expected)
    return;
  std::printf("FAIL: %s was offered '%s', expected '%s'\n", installed, got.c_str(), expected);
  failed = 1;
}
int main() {
  // GitHub's prerelease mark is set by hand: the tag alone must decide.
  for (bool mark : {false, true}) {
    auto alpha = release("v0.7.5-alpha", mark), beta = release("v0.8.0-beta", mark), beta2 = release("v0.8.1-beta", mark),
         stable = release("v1.0.0", false);
    offered("v0.7.5-alpha", beta + "," + alpha, "v0.8.0-beta");
    offered("v0.7.5-alpha", alpha + "," + beta, "v0.8.0-beta");
    offered("v0.6.0-alpha", alpha + "," + beta, "v0.8.0-beta");
    offered("v0.8.0-beta", alpha, "");
    offered("v0.8.0-beta", beta + "," + alpha, "");
    offered("v0.8.0-beta", alpha + "," + beta2 + "," + beta, "v0.8.1-beta");
    // The same number: a beta follows an alpha, the regular release follows both.
    offered("v0.8.0-alpha", beta, "v0.8.0-beta");
    offered("v0.8.0-beta", release("v0.8.0-alpha", mark), "");
    offered("v1.0.0-beta", stable, "v1.0.0");
    // 1.0 is newer than every alpha and beta, and is never offered one.
    for (auto old : {"v0.7.5-alpha", "v0.8.0-beta", "v0.8.1-beta", "v0.99.9-beta"})
      offered(old, beta2 + "," + stable + "," + beta + "," + alpha, "v1.0.0");
    offered("v1.0.0", stable + "," + beta2 + "," + beta + "," + alpha, "");
    offered("v1.0.0", stable + "," + release("v1.1.0-beta", mark), "");
  }
  if (!failed)
    std::puts("update path: passed");
  return failed;
}
