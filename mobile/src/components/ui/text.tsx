import { Text as NativeText, type TextProps } from 'react-native';
import type { VariantProps } from 'tailwind-variants';
import { tv } from '@/components/ui/variants';

const text = tv({
  variants: {
    variant: {
      hero: 'text-hero font-bold tracking-tighter',
      display: 'text-display font-semibold tracking-tight',
      title: 'text-title font-normal ios:font-bold ios:tracking-tight',
      headline: 'text-headline font-semibold',
      body: 'text-body ios:text-body-ios',
      detail: 'text-detail tabular-nums',
      caption: 'text-caption',
    },
    tone: {
      text: 'text-text',
      muted: 'text-muted',
      accent: 'text-accent',
      error: 'text-error',
      live: 'text-live',
    },
  },
  defaultVariants: { variant: 'body', tone: 'text' },
});

export function Text({
  variant,
  tone,
  className,
  ...props
}: TextProps & VariantProps<typeof text> & { className?: string }) {
  return <NativeText className={text({ variant, tone, className })} {...props} />;
}
