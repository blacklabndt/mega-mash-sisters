import { createTheme } from "flowbite-react";

// Flowbite's components, smaller and quieter: this is a tool window, not a web page. The colours are in index.css.
const field = {
  field: {
    input: {
      sizes: { sm: "h-8 px-2.5 py-0 text-sm sm:text-sm" },
      withAddon: { off: "rounded-md" },
      colors: {
        gray: "border-gray-300 bg-white text-gray-900 focus:border-primary-600 focus:ring-primary-600 dark:border-gray-600 dark:bg-gray-900 dark:text-gray-50 dark:focus:border-primary-500 dark:focus:ring-primary-500",
      },
    },
  },
};

export const theme = createTheme({
  button: {
    base: "rounded-md whitespace-nowrap focus:ring-0",
    size: { xs: "h-7 px-2.5 text-xs", sm: "h-8 px-3 text-sm" },
    color: {
      default:
        "bg-primary-700 hover:bg-primary-800 dark:bg-primary-500 dark:hover:bg-primary-400 text-white dark:text-gray-950",
      red: "bg-red-700 text-white hover:bg-red-800 dark:bg-red-600 dark:hover:bg-red-700",
      alternative:
        "border-gray-300 bg-white text-gray-800 hover:bg-gray-100 hover:text-gray-900 dark:border-gray-600 dark:bg-gray-800 dark:text-gray-100 dark:hover:bg-gray-700",
    },
  },
  sidebar: {
    root: {
      collapsed: { on: "w-14", off: "w-52" },
      inner: "rounded-none bg-transparent px-2 py-3 dark:bg-transparent",
    },
    itemGroup: { base: "mt-3 space-y-0.5 pt-3" },
    item: {
      base: "h-9 w-full cursor-default justify-start rounded-md px-2.5 py-0 text-left text-sm hover:bg-gray-200 dark:hover:bg-gray-800",
      icon: { base: "h-5 w-5" },
      active:
        "bg-white font-semibold ring-1 ring-gray-200 hover:bg-white dark:bg-gray-800 dark:ring-gray-700",
    },
  },
  textInput: field,
  select: {
    field: {
      select: {
        ...field.field.input,
        sizes: { sm: "h-8 py-0 pr-9 pl-2.5 text-sm sm:text-sm" },
      },
    },
  },
  label: { root: { base: "text-sm font-medium" } },
  toggleSwitch: { root: { label: "ms-2 mt-0 font-normal" } },
  progress: { base: "bg-gray-200 dark:bg-gray-700" },
  timeline: {
    item: {
      root: { vertical: "mb-0 ml-0" },
      content: {
        time: {
          base: "mb-0 text-xs leading-5 text-gray-600 dark:text-gray-400",
        },
      },
      point: {
        marker: {
          icon: { wrapper: "bg-white ring-0 dark:bg-gray-900" },
        },
      },
    },
  },
  accordion: {
    root: { flush: { off: "rounded-none border-0 border-b" } },
    title: {
      base: "px-4 py-2 text-sm font-normal text-gray-800 first:rounded-none last:rounded-none dark:text-gray-200",
      heading: "w-full",
      flush: {
        off: "hover:bg-gray-50 focus:ring-0 dark:hover:bg-gray-800",
      },
      arrow: { base: "h-5 w-5" },
      open: {
        on: "bg-gray-50 text-gray-900 dark:bg-gray-800 dark:text-white",
      },
    },
    content: { base: "px-4 py-3 first:rounded-none last:rounded-none" },
  },
  alert: {
    base: "border p-3",
    rounded: "rounded-md",
    color: {
      success:
        "border-green-200 bg-green-50 text-green-900 dark:border-green-900 dark:bg-green-950 dark:text-green-200",
      info: "border-blue-200 bg-blue-50 text-blue-900 dark:border-blue-900 dark:bg-blue-950 dark:text-blue-200",
      warning:
        "border-amber-300 bg-amber-50 text-amber-900 dark:border-amber-900 dark:bg-amber-950 dark:text-amber-200",
      failure:
        "border-red-200 bg-red-50 text-red-900 dark:border-red-900 dark:bg-red-950 dark:text-red-200",
    },
  },
  modal: {
    content: {
      inner: "rounded-lg text-gray-900 dark:bg-gray-800 dark:text-gray-50",
    },
    body: { base: "p-5" },
    footer: { base: "flex-wrap justify-end gap-2 border-0 px-5 pt-0 pb-5" },
  },
  toast: {
    root: {
      base: "max-w-md border border-gray-200 text-gray-800 shadow-lg dark:border-gray-700 dark:text-gray-100",
    },
  },
  kbd: {
    root: { base: "rounded px-1.5 py-0.5 font-[inherit] text-[11px]" },
  },
});
