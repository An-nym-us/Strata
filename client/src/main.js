// Starts the client: the routes (home, an action with the trail of records opened in it, the
// person's own account), and the components that are used by name inside each other.
import { createApp, defineAsyncComponent, h } from 'vue'
import { createRouter, createWebHashHistory } from 'vue-router'

import Account from './components/Account.vue'
import ActionPage from './components/ActionPage.vue'
import Apps from './components/Apps.vue'
import ActivityCard from './components/ActivityCard.vue'
import ActivityIcon from './components/ActivityIcon.vue'
import ActivityPlan from './components/ActivityPlan.vue'
import ActivityView from './components/ActivityView.vue'
import AppIcon from './components/AppIcon.vue'
import ChatterPanel from './components/ChatterPanel.vue'
import ChatterWriter from './components/ChatterWriter.vue'
import FaceMark from './components/FaceMark.vue'
import PeopleBox from './components/PeopleBox.vue'
import App from './components/App.vue'
import CalendarDays from './components/CalendarDays.vue'
import CalendarMonth from './components/CalendarMonth.vue'
import CalendarView from './components/CalendarView.vue'
import CalendarYear from './components/CalendarYear.vue'
import DayRow from './components/DayRow.vue'
import ChangeMany from './components/ChangeMany.vue'
import DialogBox from './components/DialogBox.vue'
import ExportDialog from './components/ExportDialog.vue'
import GearMenu from './components/GearMenu.vue'
import ImportDialog from './components/ImportDialog.vue'
import GanttView from './components/GanttView.vue'
import RecordPopover from './components/RecordPopover.vue'
import TimeBar from './components/TimeBar.vue'
import ControlPanel from './components/ControlPanel.vue'
import CountUp from './components/CountUp.vue'
import FieldMenu from './components/FieldMenu.vue'
import FieldValue from './components/FieldValue.vue'
import FieldWidget from './components/FieldWidget.vue'
import FormNode from './components/FormNode.vue'
import FormView from './components/FormView.vue'
import Home from './components/Home.vue'
import KanbanCard from './components/KanbanCard.vue'
import KanbanNode from './components/KanbanNode.vue'
import KanbanView from './components/KanbanView.vue'
import ListView from './components/ListView.vue'
import Many2manyTags from './components/Many2manyTags.vue'
import Many2one from './components/Many2one.vue'
import ReferenceField from './components/ReferenceField.vue'
import RecordCount from './components/RecordCount.vue'
import RoleRights from './components/RoleRights.vue'
import PivotOpen from './components/PivotOpen.vue'
import PivotView from './components/PivotView.vue'
import Preferences from './components/Preferences.vue'
import RolesPicker from './components/RolesPicker.vue'
import RowEditor from './components/RowEditor.vue'
import SettingsView from './components/SettingsView.vue'
import StageBar from './components/StageBar.vue'
import TotalCell from './components/TotalCell.vue'
import UserAccess from './components/UserAccess.vue'
import ViewIcon from './components/ViewIcon.vue'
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
    { path: '/a/:action([\\w.]+)/:trail*', name: 'action', component: ActionPage },
    { path: '/account', name: 'account', component: Account },
    { path: '/apps', name: 'apps', component: Apps },
    { path: '/preferences', name: 'preferences', component: Preferences },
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
app.component('ActivityCard', ActivityCard)
app.component('ActivityIcon', ActivityIcon)
app.component('ActivityPlan', ActivityPlan)
app.component('ActivityView', ActivityView)
app.component('AppIcon', AppIcon)
app.component('CalendarDays', CalendarDays)
app.component('CalendarMonth', CalendarMonth)
app.component('CalendarView', CalendarView)
app.component('CalendarYear', CalendarYear)
app.component('ChatterPanel', ChatterPanel)
app.component('ChatterWriter', ChatterWriter)
app.component('ChangeMany', ChangeMany)
app.component('DialogBox', DialogBox)
app.component('ExportDialog', ExportDialog)
app.component('GearMenu', GearMenu)
app.component('ImportDialog', ImportDialog)
app.component('DayRow', DayRow)
app.component('FaceMark', FaceMark)
app.component('GanttView', GanttView)
app.component('RecordPopover', RecordPopover)
app.component('TimeBar', TimeBar)
app.component('ControlPanel', ControlPanel)
app.component('CountUp', CountUp)
app.component('FieldMenu', FieldMenu)
app.component('FieldValue', FieldValue)
app.component('FieldWidget', FieldWidget)
app.component('FormNode', FormNode)
app.component('FormView', FormView)
// With the drawing library, fetched when the first chart is opened.
app.component('GraphView', defineAsyncComponent({ loader: () => import('./components/GraphView.vue'), loadingComponent: () => h('div', { class: 'empty' }, t('Cooking...')), delay: 0 }))
app.component('KanbanCard', KanbanCard)
app.component('KanbanNode', KanbanNode)
app.component('KanbanView', KanbanView)
app.component('ListView', ListView)
app.component('Many2one', Many2one)
app.component('ReferenceField', ReferenceField)
app.component('Many2manyTags', Many2manyTags)
app.component('PeopleBox', PeopleBox)
app.component('PivotOpen', PivotOpen)
app.component('PivotView', PivotView)
app.component('RecordCount', RecordCount)
app.component('RoleRights', RoleRights)
app.component('RolesPicker', RolesPicker)
app.component('RowEditor', RowEditor)
app.component('SettingsView', SettingsView)
app.component('StageBar', StageBar)
app.component('TotalCell', TotalCell)
app.component('UserAccess', UserAccess)
app.component('ViewIcon', ViewIcon)
app.component('X2manyList', X2manyList)
app.component('X2manyRow', X2manyRow)
app.use(router)
app.mount('#app')
