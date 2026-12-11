import { createApp } from 'vue'
import { createRouter, createWebHashHistory } from 'vue-router'

import { ActionPage } from './components/ActionPage.js'
import { App } from './components/App.js'
import { FieldWidget } from './components/FieldWidget.js'
import { FormNode } from './components/FormNode.js'
import { FormView } from './components/FormView.js'
import { Home } from './components/Home.js'
import { ListView } from './components/ListView.js'
import { Many2manyTags, Many2one } from './components/Relations.js'
import { X2manyList, X2manyRow } from './components/X2manyList.js'
import { session } from './api.js'
import { setTheme } from './store.js'
import { t } from './texts.js'
import './style.css'

const router = createRouter({
  history: createWebHashHistory(),
  routes: [
    { path: '/', name: 'home', component: Home },
    // record: nothing for the list, "new", or a record's id
    { path: '/a/:action(\\d+)/:record?', name: 'action', component: ActionPage },
    { path: '/:rest(.*)*', redirect: '/' },
  ],
})

setTheme(session.theme) // before anything is drawn

const app = createApp(App)
app.config.globalProperties.t = t
// By name, as the screens are made of each other (a form holds lists, whose rows hold fields).
app.component('FieldWidget', FieldWidget)
app.component('FormNode', FormNode)
app.component('FormView', FormView)
app.component('ListView', ListView)
app.component('Many2one', Many2one)
app.component('Many2manyTags', Many2manyTags)
app.component('X2manyList', X2manyList)
app.component('X2manyRow', X2manyRow)
app.use(router)
app.mount('#app')
