// Starts the client: the routes (home, an action with the trail of records opened in it, the
// person's own account), and the components that are used by name inside each other.
import { createApp } from 'vue'
import { createRouter, createWebHashHistory } from 'vue-router'

import Account from './components/Account.vue'
import ActionPage from './components/ActionPage.vue'
import App from './components/App.vue'
import CountUp from './components/CountUp.vue'
import FieldWidget from './components/FieldWidget.vue'
import FormNode from './components/FormNode.vue'
import FormView from './components/FormView.vue'
import Home from './components/Home.vue'
import ListView from './components/ListView.vue'
import Many2manyTags from './components/Many2manyTags.vue'
import Many2one from './components/Many2one.vue'
import RoleRights from './components/RoleRights.vue'
import RolesPicker from './components/RolesPicker.vue'
import UserAccess from './components/UserAccess.vue'
import X2manyList from './components/X2manyList.vue'
import X2manyRow from './components/X2manyRow.vue'
import { session } from './api.js'
import { slideOf } from './motion.js'
import { setTheme, state } from './store.js'
import { t } from './texts.js'
import './style.css'

const router = createRouter({
  history: createWebHashHistory(),
  routes: [
    { path: '/', name: 'home', component: Home },
    // trail: nothing for the list, or a record and the records reached from it (trail.js)
    { path: '/a/:action(\\d+)/:trail*', name: 'action', component: ActionPage },
    { path: '/account', name: 'account', component: Account },
    { path: '/:rest(.*)*', redirect: '/' },
  ],
})

// Before the next screen is drawn, the way it comes in: deeper from the right, back from the left.
router.beforeEach((to, from) => {
  state.slide = slideOf(from, to)
})

setTheme(session.theme) // before anything is drawn

const app = createApp(App)
app.config.globalProperties.t = t
// The field of a screen to type in first. HTML's own autofocus works only while a page loads.
app.directive('focus', { mounted: (element, { value = true }) => value && element.focus() })
// By name, as the screens are made of each other (a form holds lists, whose rows hold fields).
app.component('CountUp', CountUp)
app.component('FieldWidget', FieldWidget)
app.component('FormNode', FormNode)
app.component('FormView', FormView)
app.component('ListView', ListView)
app.component('Many2one', Many2one)
app.component('Many2manyTags', Many2manyTags)
app.component('RoleRights', RoleRights)
app.component('RolesPicker', RolesPicker)
app.component('UserAccess', UserAccess)
app.component('X2manyList', X2manyList)
app.component('X2manyRow', X2manyRow)
app.use(router)
app.mount('#app')
