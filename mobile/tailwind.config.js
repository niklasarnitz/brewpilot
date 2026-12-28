const { hairlineWidth, platformColor, platformSelect } = require('nativewind/theme');

// iOS uses system colors; Android uses Material You colors set at the root (src/theme/theme-root.tsx).
const color = (ios, name) =>
  platformSelect({ ios: platformColor(ios), default: `var(--color-${name})` });

/** @type {import('tailwindcss').Config} */
module.exports = {
  content: ['./src/**/*.{ts,tsx}'],
  presets: [require('nativewind/preset')],
  theme: {
    extend: {
      colors: {
        page: color('systemGroupedBackground', 'page'),
        card: color('secondarySystemGroupedBackground', 'card'),
        text: color('label', 'text'),
        muted: color('secondaryLabel', 'muted'),
        accent: color('systemBlue', 'accent'),
        line: color('opaqueSeparator', 'line'),
        error: color('systemRed', 'error'),
        // Fixed, because Material You has no green of its own.
        live: '#30D158',
        'chart-weight': '#0A84FF',
        'chart-flow': '#30D158',
      },
      // Type scale of the app. Use them through <Text variant> (src/components/ui/text.tsx).
      fontSize: {
        caption: ['13px', '20px'],
        detail: ['14px', '20px'],
        body: ['16px', '23px'],
        'body-ios': ['17px', '23px'],
        headline: ['19px', '25px'],
        title: ['28px', '34px'],
        display: ['34px', '41px'],
        hero: ['46px', '54px'],
      },
      fontFamily: {
        mono: platformSelect({ ios: 'Menlo', default: 'monospace' }),
      },
      borderWidth: {
        hairline: hairlineWidth(),
      },
    },
  },
  plugins: [],
};
