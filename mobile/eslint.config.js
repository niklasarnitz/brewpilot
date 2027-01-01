// https://docs.expo.dev/guides/using-eslint/

const expoConfig = require('eslint-config-expo/flat');
const tailwind = require('eslint-plugin-better-tailwindcss');
const relativeImports = require('eslint-plugin-no-relative-import-paths');
const perfectionist = require('eslint-plugin-perfectionist');
const { defineConfig } = require('eslint/config');
const unicorn = require('eslint-plugin-unicorn').default;
const typescript = require('typescript-eslint');

const noStyleSheet = { name: 'react-native', importNames: ['StyleSheet'], message: 'Style with className.' };

// Lint against NativeWind's native preset, which defines ios:, android: and native: variants.
process.env.TAILWIND_MODE ??= 'lint';

// React Native views that NativeWind styles through className. Skia, @expo/ui and
// Reanimated (Animated.View) keep their style props.
const styled = 'View|Text|ScrollView|FlatList|SectionList|Pressable|TextInput|SafeAreaView|KeyboardAvoidingView|Image';

// A class that spaces children, also with a variant like ios:gap-3.
const gap = String.raw`(^|[\s:])gap-`;

module.exports = defineConfig([
  expoConfig,
  {
    ignores: ['dist/*'],
  },
  {
    // Import from src as @/. `npm run lint -- --fix` rewrites relative imports.
    files: ['src/**/*.{ts,tsx}'],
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
  // Version 66 and later need ESLint 10.
  unicorn.configs.recommended,
  {
    rules: {
      // import { join } from 'node:path' is fine.
      'unicorn/import-style': 'off',
      // TypeScript checks what a passed function gets.
      'unicorn/no-array-callback-reference': 'off',
      // It demands toSorted, which Hermes lacks.
      'unicorn/no-array-sort': 'off',
      // (await read()).link is short and clear.
      'unicorn/no-await-expression-member': 'off',
      // It allows a nested one in parentheses. ESLint's own rule allows none.
      'unicorn/no-nested-ternary': 'off',
      'no-nested-ternary': 'error',
      // React, SQLite and the decoded machine data use null.
      'unicorn/no-null': 'off',
      // undefined says that a value is missing. Without it, the type would be void.
      'unicorn/no-useless-undefined': 'off',
      // Hex numbers are bytes of the protocol, not grouped.
      'unicorn/numeric-separators-style': ['error', { hexadecimal: { onlyIfContainsSeparator: true } }],
      // A file may use what it also exports.
      'unicorn/prefer-export-from': ['error', { checkUsedVariables: false }],
      // Shot IDs are bigint, which Math.max does not take.
      'unicorn/prefer-math-min-max': 'off',
      // Metro loads images with require, and the config files as CommonJS.
      'unicorn/prefer-module': 'off',
      // props, ref, params and the like are React's own names.
      'unicorn/prevent-abbreviations': 'off',
      // Braces only where a case declares something.
      'unicorn/switch-case-braces': ['error', 'avoid'],
    },
  },
  {
    // reduce passes a state through a list of steps.
    files: ['**/*.test.{ts,tsx}'],
    rules: { 'unicorn/no-array-reduce': 'off' },
  },
  {
    // Off because the order has a meaning:
    // sort-objects, sort-variable-declarations: decoders read bytes in this order, and some objects are shown in it.
    // sort-classes: the byte reader and the connection stand in the order they run.
    // sort-modules: helpers stand before what uses them, and constants must.
    // sort-arrays, sort-maps, sort-sets, sort-switch-case: in the order of the protocol or grouped by meaning.
    // The other rules, like sort-enums, have nothing to sort here.
    files: ['**/*.{js,ts,tsx}'],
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
        {
          paths: [noStyleSheet, {
            name: 'react-native',
            importNames: ['FlatList', 'SectionList', 'VirtualizedList'],
            message: 'Use List from @/components/ui/list.',
          }],
        },
      ],
      'no-restricted-syntax': [
        'error',
        {
          // vars() sets theme variables, which only a style prop can do.
          selector: `JSXOpeningElement[name.name=/^(${styled})$/] > JSXAttribute[name.name=/(^s|S)tyle$/]:not(:has(CallExpression[callee.name='vars']))`,
          message: 'Style React Native views with className, not style.',
        },
        {
          selector: `JSXAttribute[name.name='className']:has(:matches(Literal[value=/${gap}/], TemplateElement[value.raw=/${gap}/])):not(:has(:matches(Literal[value=/flex-row/], TemplateElement[value.raw=/flex-row/])))`,
          message: 'Set the spacing of a vertical stack with VStack, or spacing on a Card.',
        },
        {
          // The same classes kept in a variable first.
          selector: `VariableDeclarator > Literal.init[value=/${gap}/]:not([value=/flex-row/])`,
          message: 'Set the spacing of a vertical stack with VStack, or spacing on a Card.',
        },
        {
          // no-restricted-imports misses Animated.FlatList.
          selector: ':matches(MemberExpression, JSXMemberExpression)[property.name=/^(FlatList|SectionList|VirtualizedList)$/]',
          message: 'Use List from @/components/ui/list.',
        },
        {
          selector: "MemberExpression:matches([property.name='toSorted'], [property.value='toSorted'])",
          message: 'Hermes has no toSorted. Use [...items].sort(…).',
        },
        {
          // What react/jsx-no-bind misses: functions in objects, arrays, conditions and type assertions.
          selector: ':matches(JSXAttribute, JSXSpreadAttribute) Property > :function, JSXAttribute > JSXExpressionContainer :matches(LogicalExpression, ConditionalExpression, TSAsExpression, TSNonNullExpression, TSSatisfiesExpression, ArrayExpression) > :function',
          message: 'Wrap the function in useCallback.',
        },
      ],
    },
  },
  {
    // Tests are as type safe as the app: the compiler checks fixtures, fakes and expected values.
    files: ['**/*.test.{ts,tsx}'],
    rules: {
      // A fake may be async without waiting for anything.
      '@typescript-eslint/require-await': 'off',
      'no-restricted-imports': [
        'error',
        { paths: [{ name: 'vitest', importNames: ['assert'], message: 'Use assert from @/test/assert, which checks the type of the expected value.' }] },
      ],
      'no-restricted-syntax': [
        'error',
        {
          selector: 'TSAsExpression > TSAsExpression.expression[typeAnnotation.type=/^TS(Unknown|Any|Never)Keyword$/], TSAsExpression[typeAnnotation.type=/^TS(Any|Never)Keyword$/]',
          message: 'Build a value of the right type instead of casting around the compiler.',
        },
        {
          selector: ":not(MemberExpression[property.name='rejects']) > CallExpression[callee.name='expect']",
          message: 'expect takes an expected value of any type. Use assert, and expect only for .rejects.',
        },
        {
          selector: "CallExpression[callee.object.name='assert'][callee.property.name=/^(equal|deepEqual|notEqual|notDeepEqual)$/]",
          message: 'Use the strict variant.',
        },
      ],
    },
  },
  {
    // List itself is built on FlatList.
    files: ['src/components/ui/list.tsx'],
    rules: { 'no-restricted-imports': ['error', { paths: [noStyleSheet] }] },
  },
]);
