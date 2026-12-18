// Signs the generated Android release build with the owner's private key.
//
// The Expo template signs release builds with its public debug keystore, so anyone could build an
// "update" that Android accepts over the installed app. This plugin gives app/build.gradle a
// `release` signing config that reads its values from Gradle properties (-P) or environment
// variables, and makes release tasks fail when they are missing instead of using the debug key.
//
//   BREWPILOT_RELEASE_STORE_FILE      absolute path of the PKCS12 keystore
//   BREWPILOT_RELEASE_STORE_PASSWORD  keystore password
//   BREWPILOT_RELEASE_KEY_ALIAS       key alias
//   BREWPILOT_RELEASE_KEY_PASSWORD    optional, defaults to the keystore password
const { withAppBuildGradle } = require('expo/config-plugins');

const MARKER = 'BREWPILOT_RELEASE_STORE_FILE';

const HELPER = `def brewpilotSigning = { String name ->
    (findProperty(name) ?: System.getenv(name))?.toString()?.trim() ?: null
}

`;

const RELEASE_SIGNING_CONFIG = `        release {
            def storeFilePath = brewpilotSigning('BREWPILOT_RELEASE_STORE_FILE')
            if (storeFilePath) {
                storeFile file(storeFilePath)
                storeType 'pkcs12'
                storePassword brewpilotSigning('BREWPILOT_RELEASE_STORE_PASSWORD')
                keyAlias brewpilotSigning('BREWPILOT_RELEASE_KEY_ALIAS')
                keyPassword brewpilotSigning('BREWPILOT_RELEASE_KEY_PASSWORD') ?: brewpilotSigning('BREWPILOT_RELEASE_STORE_PASSWORD')
            }
        }
`;

const RELEASE_GUARD = `
// Release builds must be signed with the BrewPilot release key. Without it, fail instead of
// producing an APK that is signed with the public debug key or not signed at all.
gradle.taskGraph.whenReady { graph ->
    def releaseRequested = graph.allTasks.any { it.project == project && it.name ==~ /(assemble|bundle|package|install)Release/ }
    if (!releaseRequested) return
    def missing = ['BREWPILOT_RELEASE_STORE_FILE', 'BREWPILOT_RELEASE_STORE_PASSWORD', 'BREWPILOT_RELEASE_KEY_ALIAS'].findAll { !brewpilotSigning(it) }
    if (missing) {
        throw new GradleException("Release builds must be signed with the BrewPilot release key, but these are not set: \${missing.join(', ')}. " +
            "Pass them as Gradle properties (-P) or environment variables. Refusing to fall back to the debug key.")
    }
    def keystore = file(brewpilotSigning('BREWPILOT_RELEASE_STORE_FILE'))
    if (!keystore.isFile()) {
        throw new GradleException("BREWPILOT_RELEASE_STORE_FILE points to \${keystore}, which is not a file. Refusing to fall back to the debug key.")
    }
}
`;

function applyReleaseSigning(contents) {
  if (contents.includes(MARKER)) return contents; // already applied (prebuild without --clean)

  const androidBlock = /^android \{\n/m;
  const signingConfigs = /^( {4})signingConfigs \{\n/m;
  const releaseBuildType = /(buildTypes \{[\s\S]*?\n {8}release \{[\s\S]*?)signingConfig signingConfigs\.debug/;
  if (!androidBlock.test(contents) || !signingConfigs.test(contents) || !releaseBuildType.test(contents)) {
    throw new Error(
      'with-release-signing: android/app/build.gradle no longer matches the Expo template ' +
        '(android {}, signingConfigs {} or buildTypes.release {} not found). Update plugins/with-release-signing.js.'
    );
  }

  let result = contents
    .replace(androidBlock, (match) => HELPER + match)
    .replace(signingConfigs, (match) => match + RELEASE_SIGNING_CONFIG)
    .replace(releaseBuildType, '$1signingConfig signingConfigs.release')
    // The template's comment tells people to generate their own keystore; that is what this plugin does.
    .replace(/ *\/\/ Caution! In production[^\n]*\n *\/\/ see https:\/\/reactnative\.dev\/docs\/signed-apk-android\.\n/, '');

  return result.replace(/\n*$/, '\n') + RELEASE_GUARD;
}

module.exports = function withReleaseSigning(config) {
  return withAppBuildGradle(config, (config) => {
    if (config.modResults.language !== 'groovy') {
      throw new Error('with-release-signing: only a Groovy android/app/build.gradle is supported.');
    }
    config.modResults.contents = applyReleaseSigning(config.modResults.contents);
    return config;
  });
};
