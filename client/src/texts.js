// The client's own texts ("Save", "New"). What apps show (menus, labels,
// views) is translated by the server; these few belong to the client.
import { session } from './api.js'

const TEXTS = {
  fr: {
    Apps: 'Applications',
    New: 'Nouveau',
    Save: 'Enregistrer',
    Discard: 'Annuler',
    Delete: 'Supprimer',
    'Search...': 'Rechercher...',
    'Group by': 'Regrouper par',
    Nothing: 'Rien',
    Yes: 'Oui',
    No: 'Non',
    'Loading...': 'Chargement...',
    'Nothing here yet.': 'Rien ici pour le moment.',
    'No records match.': 'Aucun enregistrement ne correspond.',
    'Add a line': 'Ajouter une ligne',
    'Delete {0} record(s)? This cannot be undone.': 'Supprimer {0} enregistrement(s) ? Cette action est irréversible.',
    'Delete this record? This cannot be undone.': 'Supprimer cet enregistrement ? Cette action est irréversible.',
    'Discard the changes?': 'Abandonner les modifications ?',
    'Fill in: {0}': 'À remplir : {0}',
    'Unsaved changes': 'Modifications non enregistrées',
    Saved: 'Enregistré',
    'This record no longer exists.': "Cet enregistrement n'existe plus.",
    'No app with a menu is installed.': "Aucune application avec un menu n'est installée.",
    'Install one when starting the server:': "Installez-en une au démarrage du serveur :",
    Language: 'Langue',
    None: 'Aucun',
    'the first {0} of {1}': 'les {0} premiers sur {1}',
    'Search to add...': 'Rechercher pour ajouter...',
    Total: 'Total',
    Filters: 'Filtres',
    'Group By': 'Regrouper par',
    'Switch to light': 'Passer au thème clair',
    'Switch to dark': 'Passer au thème sombre',
    Login: 'Identifiant',
    Password: 'Mot de passe',
    'Log in': 'Se connecter',
    'Log out': 'Se déconnecter',
    'Checking...': 'Vérification...',
    'Wrong login or password.': 'Identifiant ou mot de passe incorrect.',
    'Too many attempts are waiting. Try again in a moment.': 'Trop de tentatives en attente. Réessayez dans un instant.',
    'That password is wrong.': 'Ce mot de passe est incorrect.',
    'Choose a new password': 'Choisissez un nouveau mot de passe',
    'Before anything else, choose a password of your own.': "Avant toute chose, choisissez un mot de passe qui vous est propre.",
    'Current password': 'Mot de passe actuel',
    'New password': 'Nouveau mot de passe',
    'New password, again': 'Nouveau mot de passe, encore',
    '8 characters or more.': '8 caractères ou plus.',
    'The two new passwords are not the same.': 'Les deux nouveaux mots de passe ne sont pas identiques.',
    'Change password': 'Changer le mot de passe',
    'Password changed': 'Mot de passe changé',
  },
}

// What the server's word for a refused login or password reads as. Its own sentence stands for the rest
// (why a new password is too weak, say).
const PROBLEMS = {
  wrong_login: 'Wrong login or password.',
  busy: 'Too many attempts are waiting. Try again in a moment.',
  wrong_password: 'That password is wrong.',
}

export function problemText(failure) {
  return PROBLEMS[failure.code] ? t(PROBLEMS[failure.code]) : failure.message || String(failure)
}

export function t(source, ...args) {
  const table = TEXTS[session.lang] || TEXTS[session.lang.split('_')[0]]
  const text = (table && table[source]) || source
  return text.replace(/\{(\d+)\}/g, (whole, index) => (index < args.length ? String(args[index]) : whole))
}
