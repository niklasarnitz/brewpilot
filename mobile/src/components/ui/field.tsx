import { useCallback, useRef, type ReactNode, type Ref } from "react";
import { Pressable, View } from "react-native";
import {
  Host,
  TextInput,
  type TextInputProps,
  type TextInputRef,
} from "@expo/ui";
import { Text } from "@/components/ui/text";
import { tv } from "@/components/ui/variants";
import { useColors } from "@/theme/colors";

const field = tv({ base: "min-h-12 justify-center rounded-xl bg-page px-3" });

type FieldProps = Readonly<
  TextInputProps & { ref?: Ref<TextInputRef | null>; className?: string }
>;

// The native input is only as tall as its text, so taps on the rest of the box would miss it.
// The box itself focuses the input, which makes the whole visible field tappable.
export function Field({
  ref,
  className,
  ...props
}: FieldProps) {
  const colors = useColors();
  const input = useRef<TextInputRef | null>(null);

  const attach = useCallback(
    (value: TextInputRef | null) => {
      input.current = value;
      if (typeof ref === "function") ref(value);
      else if (ref) ref.current = value;
    },
    [ref],
  );

  const focus = useCallback(() => input.current?.focus(), []);

  return (
    <Pressable
      accessible={false}
      disabled={props.editable === false}
      onPress={focus}
      className={field({ className })}
    >
      <Host matchContents={{ vertical: true }} style={{ width: "100%" }}>
        <TextInput
          ref={attach}
          placeholderTextColor={colors.placeholder}
          {...props}
        />
      </Host>
    </Pressable>
  );
}

// Text has its label above the field. Children sit next to the label.
export function TextField({
  icon,
  label,
  children,
  ...props
}: FieldProps & Readonly<{ icon?: ReactNode; label: string; children?: ReactNode }>) {
  return (
    <View className="gap-1">
      <View className="flex-row items-center gap-2">
        {icon}
        <Text variant="detail" tone="muted" className="flex-1">
          {label}
        </Text>
        {children}
      </View>
      <Field accessibilityLabel={label} {...props} />
    </View>
  );
}

// Numbers have their label on the left.
export function NumberField({
  icon,
  label,
  decimal = false,
  ...props
}: FieldProps & Readonly<{ icon?: ReactNode; label: string; decimal?: boolean }>) {
  return (
    <View className="flex-row items-center gap-3">
      {icon}
      <Text className="flex-1">{label}</Text>
      <Field
        className="w-32"
        accessibilityLabel={label}
        textAlign="center"
        selectTextOnFocus
        keyboardType={decimal ? "decimal-pad" : "number-pad"}
        {...props}
      />
    </View>
  );
}
