/// <reference types="vite/client" />

declare module "*.vue" {
  import type { DefineComponent } from "vue";
  const component: DefineComponent<object, object, unknown>;
  export default component;
}

/** 壳在插件 webview 的 initialization_script 注入的 API(P1 由 @cliptools/api SDK 承接) */
interface Window {
  __cliptools: {
    invoke: (domain: string, method: string, args?: object) => Promise<unknown>;
  };
}
