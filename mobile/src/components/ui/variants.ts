import { createTV } from 'tailwind-variants';

// tailwind-merge must know the theme's font sizes, or it reads text-body as a color and drops text-text.
export const tv = createTV({
  twMergeConfig: {
    extend: {
      classGroups: {
        'font-size': [{ text: ['caption', 'detail', 'body', 'body-ios', 'headline', 'title', 'display', 'hero'] }],
      },
    },
  },
});
