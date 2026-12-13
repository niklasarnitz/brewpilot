const { getDefaultConfig } = require('expo/metro-config');
const { withNativeWind } = require('nativewind/metro');

// inlineRem 16 keeps Tailwind sizes in points as on the web: p-4 is 16, not NativeWind's default 14.
module.exports = withNativeWind(getDefaultConfig(__dirname), { input: './src/global.css', inlineRem: 16 });
