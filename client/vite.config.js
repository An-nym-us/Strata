import { defineConfig } from 'vite'

// Components are plain .js files with their template as text, so Vue's build
// that reads templates in the browser is used and no Vue plugin is needed.
// While developing, /api goes to a Strata server on this computer:
//   strata serve build/apps --install sale
export default defineConfig({
  resolve: { alias: { vue: 'vue/dist/vue.esm-bundler.js' } },
  define: {
    __VUE_OPTIONS_API__: true,
    __VUE_PROD_DEVTOOLS__: false,
    __VUE_PROD_HYDRATION_MISMATCH_DETAILS__: false,
  },
  server: { port: 5173, strictPort: true, proxy: { '/api': 'http://127.0.0.1:8700' } },
})
