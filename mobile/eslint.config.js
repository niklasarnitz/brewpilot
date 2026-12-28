// https://docs.expo.dev/guides/using-eslint/

const expoConfig = require('eslint-config-expo/flat');
const tailwind = require('eslint-plugin-better-tailwindcss');
const relativeImports = require('eslint-plugin-no-relative-import-paths');
const perfectionist = require('eslint-plugin-perfectionist');
const { defineConfig } = require('eslint/config');
const typescript = require('typescript-eslint');

// Lint against NativeWind's native preset, which defines ios:, android: and native: variants.
process.env.TAILWIND_MODE ??= 'lint';

// React Native views that NativeWind styles through className. Skia, @expo/ui and
// Reanimated (Animated.View) keep their style props.
const styled = 'View|Text|ScrollView|FlatList|SectionList|Pressable|TextInput|SafeAreaView|KeyboardAvoidingView|Image';

module.exports = defineConfig([
  expoConfig,
  {
    ignores: ['dist/*'],
  },
  {
    // Import from src as @/. `npm run lint -- --fix` rewrites relative imports.
    files: ['src/**/*.{ts,tsx,mjs}'],
    plugins: { 'no-relative-import-paths': relativeImports },
    rules: {
      'no-relative-import-paths/no-relative-import-paths': ['error', { allowSameFolder: false, rootDir: 'src', prefix: '@' }],
    },
  },
  {
    files: ['**/*.{ts,tsx}'],
    extends: [typescript.configs.strictTypeChecked],
    languageOptions: { parserOptions: { projectService: true } },
    rules: {
      // return this.fail(…) and () => setOpen(true) are short and clear.
      '@typescript-eslint/no-confusing-void-expression': 'off',
      // Handlers may be async, as nothing uses what they return.
      '@typescript-eslint/no-misused-promises': ['error', { checksVoidReturn: { attributes: false } }],
      // The types promise more than data from Bluetooth and storage holds, and miss what changes during an await.
      // It would remove those checks.
      '@typescript-eslint/no-unnecessary-condition': 'off',
      // Numbers in texts are fine.
      '@typescript-eslint/restrict-template-expressions': ['error', { allowNumber: true }],
    },
  },
  {
    // Off because the order has a meaning:
    // sort-objects, sort-variable-declarations: decoders read bytes in this order, and some objects are shown in it.
    // sort-classes: the byte reader and the connection stand in the order they run.
    // sort-modules: helpers stand before what uses them, and constants must.
    // sort-arrays, sort-maps, sort-sets, sort-switch-case: in the order of the protocol or grouped by meaning.
    // The other rules, like sort-enums, have nothing to sort here.
    files: ['**/*.{js,mjs,ts,tsx}'],
    plugins: { perfectionist },
    settings: { perfectionist: { type: 'natural' } },
    rules: {
      'perfectionist/sort-array-includes': 'error',
      // Imports without a name, like global.css, stay where they are.
      'perfectionist/sort-imports': ['error', {
        groups: ['builtin', 'external', 'internal', ['parent', 'sibling', 'index']],
        internalPattern: ['^@/'],
        newlinesBetween: 0,
      }],
      'perfectionist/sort-intersection-types': 'error',
      'perfectionist/sort-jsx-props': ['error', {
        customGroups: [{ groupName: 'identity', elementNamePattern: '^(key|ref)$' }],
        groups: ['identity', 'unknown'],
      }],
      'perfectionist/sort-named-imports': 'error',
      'perfectionist/sort-object-types': 'error',
      'perfectionist/sort-union-types': ['error', { groups: ['unknown', 'nullish'] }],
    },
  },
  {
    files: ['**/*.test.mjs'],
    languageOptions: { globals: { Buffer: 'readonly' } },
  },
  {
    // Every option defaults to not allowed. Also finds functions declared in the component without useCallback.
    files: ['src/**/*.{ts,tsx}'],
    rules: { 'react/jsx-no-bind': 'error', 'react-hooks/exhaustive-deps': 'error' },
  },
  {
    files: ['**/*.{ts,tsx}'],
    plugins: { 'better-tailwindcss': tailwind },
    settings: {
      'better-tailwindcss': {
        tailwindConfig: 'tailwind.config.js',
        rootFontSize: 16,
        // NativeWind also maps contentContainerClassName, columnWrapperClassName and the like.
        selectors: { extends: [{ kind: 'attribute', name: String.raw`^\w+ClassName$`, match: [{ type: 'strings' }] }] },
      },
    },
    rules: {
      ...tailwind.configs['correctness-error'].rules,
      ...tailwind.configs['stylistic-error'].rules,
      'better-tailwindcss/enforce-consistent-line-wrapping': 'off',
      'better-tailwindcss/no-restricted-classes': [
        'error',
        {
          restrict: [
            { pattern: String.raw`\[([^\[\]]*?)\](?!:)`, message: 'Add a theme token to tailwind.config.js instead of an arbitrary value.' },
            { pattern: '^!|!$', message: 'Do not use the important modifier.' },
          ],
        },
      ],
      'no-restricted-imports': [
        'error',
        { paths: [{ name: 'react-native', importNames: ['StyleSheet'], message: 'Style with className.' }] },
      ],
      'no-restricted-syntax': [
        'error',
        {
          // vars() sets theme variables, which only a style prop can do.
          selector: `JSXOpeningElement[name.name=/^(${styled})$/] > JSXAttribute[name.name=/(^s|S)tyle$/]:not(:has(CallExpression[callee.name='vars']))`,
          message: 'Style React Native views with className, not style.',
        },
        {
          // What react/jsx-no-bind misses: functions in objects, arrays, conditions and type assertions.
          selector: ':matches(JSXAttribute, JSXSpreadAttribute) Property > :function, JSXAttribute > JSXExpressionContainer :matches(LogicalExpression, ConditionalExpression, TSAsExpression, TSNonNullExpression, TSSatisfiesExpression, ArrayExpression) > :function',
          message: 'Wrap the function in useCallback.',
        },
      ],
    },
  },
]);
