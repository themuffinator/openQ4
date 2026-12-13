#!/usr/bin/env python3
"""Generate and verify all 12 Apple .lproj localization bundles for mobile/apple/Resources."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
RESOURCES_DIR = REPO_ROOT / "mobile" / "apple" / "Resources"

LOCALES: tuple[str, ...] = (
    "en",
    "es",
    "fr",
    "it",
    "pl",
    "ru",
    "de",
    "pt-BR",
    "cs",
    "hu",
    "tr",
    "uk",
)

INFO_PLIST_STRINGS: dict[str, dict[str, str]] = {
    "en": {
        "NSBluetoothAlwaysUsageDescription": "openQ4 can connect to Bluetooth game controllers.",
        "NSBluetoothPeripheralUsageDescription": "openQ4 can connect to Bluetooth game controllers.",
    },
    "es": {
        "NSBluetoothAlwaysUsageDescription": "openQ4 puede conectarse a mandos de juego Bluetooth.",
        "NSBluetoothPeripheralUsageDescription": "openQ4 puede conectarse a mandos de juego Bluetooth.",
    },
    "fr": {
        "NSBluetoothAlwaysUsageDescription": "openQ4 peut se connecter aux manettes de jeu Bluetooth.",
        "NSBluetoothPeripheralUsageDescription": "openQ4 peut se connecter aux manettes de jeu Bluetooth.",
    },
    "it": {
        "NSBluetoothAlwaysUsageDescription": "openQ4 puo connettersi ai controller di gioco Bluetooth.",
        "NSBluetoothPeripheralUsageDescription": "openQ4 puo connettersi ai controller di gioco Bluetooth.",
    },
    "pl": {
        "NSBluetoothAlwaysUsageDescription": "openQ4 moze laczyc sie z kontrolerami gier Bluetooth.",
        "NSBluetoothPeripheralUsageDescription": "openQ4 moze laczyc sie z kontrolerami gier Bluetooth.",
    },
    "ru": {
        "NSBluetoothAlwaysUsageDescription": "openQ4 может подключаться к игровым контроллерам Bluetooth.",
        "NSBluetoothPeripheralUsageDescription": "openQ4 может подключаться к игровым контроллерам Bluetooth.",
    },
    "de": {
        "NSBluetoothAlwaysUsageDescription": "openQ4 kann sich mit Bluetooth-Gamecontrollern verbinden.",
        "NSBluetoothPeripheralUsageDescription": "openQ4 kann sich mit Bluetooth-Gamecontrollern verbinden.",
    },
    "pt-BR": {
        "NSBluetoothAlwaysUsageDescription": "O openQ4 pode se conectar a controles de jogo Bluetooth.",
        "NSBluetoothPeripheralUsageDescription": "O openQ4 pode se conectar a controles de jogo Bluetooth.",
    },
    "cs": {
        "NSBluetoothAlwaysUsageDescription": "openQ4 se muze pripojit k hernim ovladacum Bluetooth.",
        "NSBluetoothPeripheralUsageDescription": "openQ4 se muze pripojit k hernim ovladacum Bluetooth.",
    },
    "hu": {
        "NSBluetoothAlwaysUsageDescription": "Az openQ4 Bluetooth jatekvezerlokhoz tud csatlakozni.",
        "NSBluetoothPeripheralUsageDescription": "Az openQ4 Bluetooth jatekvezerlokhoz tud csatlakozni.",
    },
    "tr": {
        "NSBluetoothAlwaysUsageDescription": "openQ4 Bluetooth oyun kumandalarina baglanabilir.",
        "NSBluetoothPeripheralUsageDescription": "openQ4 Bluetooth oyun kumandalarina baglanabilir.",
    },
    "uk": {
        "NSBluetoothAlwaysUsageDescription": "openQ4 може підключатися до ігрових контролерів Bluetooth.",
        "NSBluetoothPeripheralUsageDescription": "openQ4 може підключатися до ігрових контролерів Bluetooth.",
    },
}

# Each key maps to all 12 locales. Format specifiers MUST match English verbatim
# and in English's order, since stringWithFormat: takes its arguments in that
# order. A translation that needs another word order names the arguments
# positionally (%2$d, %1$d, %3$@) with English's specifier for each.
LOCALIZABLE_STRINGS: dict[str, dict[str, str]] = {
    "chrome.menu": {
        "en": "Menu", "es": "Menu", "fr": "Menu", "it": "Menu",
        "pl": "Menu", "ru": "Меню", "de": "Menü", "pt-BR": "Menu",
        "cs": "Menu", "hu": "Menü", "tr": "Menü", "uk": "Меню",
    },
    "chrome.objectives": {
        "en": "Objectives", "es": "Objetivos", "fr": "Objectifs", "it": "Obiettivi",
        "pl": "Cele", "ru": "Задачи", "de": "Ziele", "pt-BR": "Objetivos",
        "cs": "Úkoly", "hu": "Célok", "tr": "Görevler", "uk": "Завдання",
    },
    "chrome.settings": {
        "en": "Settings", "es": "Ajustes", "fr": "Réglages", "it": "Impostazioni",
        "pl": "Ustawienia", "ru": "Настройки", "de": "Einstellungen", "pt-BR": "Ajustes",
        "cs": "Nastavení", "hu": "Beállítások", "tr": "Ayarlar", "uk": "Налаштування",
    },
    "loading.initializing": {
        "en": "Starting openQ4...", "es": "Iniciando openQ4...", "fr": "Démarrage d'openQ4...",
        "it": "Avvio di openQ4...", "pl": "Uruchamianie openQ4...", "ru": "Запуск openQ4...",
        "de": "openQ4 wird gestartet...", "pt-BR": "Iniciando openQ4...", "cs": "Spouštění openQ4...",
        "hu": "Az openQ4 indítása...", "tr": "openQ4 başlatılıyor...", "uk": "Запуск openQ4...",
    },
    "mods.missing": {
        "en": "%@ (missing)", "es": "%@ (falta)", "fr": "%@ (manquant)", "it": "%@ (mancante)",
        "pl": "%@ (brak)", "ru": "%@ (отсутствует)", "de": "%@ (fehlt)", "pt-BR": "%@ (ausente)",
        "cs": "%@ (chybí)", "hu": "%@ (hiányzik)", "tr": "%@ (eksik)", "uk": "%@ (відсутній)",
    },
    "mods.native_code_blocked": {
        "en": "%@ (unsupported native binaries)",
        "es": "%@ (binarios nativos no compatibles)",
        "fr": "%@ (binaires natifs non pris en charge)",
        "it": "%@ (binari nativi non supportati)",
        "pl": "%@ (nieobsługiwane pliki binarne)",
        "ru": "%@ (неподдерживаемый нативный код)",
        "de": "%@ (nicht unterstützte native Binärdateien)",
        "pt-BR": "%@ (binários nativos incompatíveis)",
        "cs": "%@ (nepodporované nativní binárky)",
        "hu": "%@ (nem támogatott natív binárisok)",
        "tr": "%@ (desteklenmeyen yerel ikili dosyalar)",
        "uk": "%@ (непідтримувані нативні бінарні файли)",
    },
    "mods.none": {
        "en": "None (base game)", "es": "Ninguno (juego base)", "fr": "Aucun (jeu de base)",
        "it": "Nessuno (gioco base)", "pl": "Brak (gra podstawowa)", "ru": "Нет (базовая игра)",
        "de": "Keiner (Basisspiel)", "pt-BR": "Nenhum (jogo base)", "cs": "Žádný (základní hra)",
        "hu": "Nincs (alapjáték)", "tr": "Yok (ana oyun)", "uk": "Немає (базова гра)",
    },
    "mods.restart_note": {
        "en": "Only data-only PK4 mods are supported on Apple mobile. Restart openQ4 to switch mods.",
        "es": "Solo se admiten mods PK4 de datos en dispositivos Apple. Reinicia openQ4 para cambiar de mod.",
        "fr": "Seuls les mods PK4 de données sont pris en charge sur Apple mobile. Redémarrez openQ4 pour changer de mod.",
        "it": "Su dispositivi Apple sono supportati solo mod PK4 di dati. Riavvia openQ4 per cambiare mod.",
        "pl": "Na urządzeniach Apple obsługiwane są tylko mody danych PK4. Uruchom ponownie openQ4, aby zmienić mod.",
        "ru": "На Apple mobile поддерживаются только PK4-моды с данными. Перезапустите openQ4 для смены мода.",
        "de": "Auf Apple-Mobilgeräten werden nur reine Daten-PK4-Mods unterstützt. Starte openQ4 neu, um den Mod zu wechseln.",
        "pt-BR": "Apenas mods PK4 de dados são suportados no Apple mobile. Reinicie o openQ4 para trocar de mod.",
        "cs": "Na zařízeních Apple jsou podporovány pouze datové PK4 mody. Pro přepnutí modu restartujte openQ4.",
        "hu": "Apple mobileszközökön csak adat-alapú PK4 modok támogatottak. A váltáshoz indítsd újra az openQ4-et.",
        "tr": "Apple mobil cihazlarda yalnızca veri tabanlı PK4 modları desteklenir. Mod değiştirmek için openQ4 uygulamasını yeniden başlatın.",
        "uk": "На Apple mobile підтримуються лише PK4-моди з даними. Перезапустіть openQ4, щоб змінити мод.",
    },
    "onboarding.case_collision": {
        "en": "Duplicate pak names differing only in capitalization: %@. Keep one copy and try again.",
        "es": "Nombres de pak duplicados que solo difieren en mayúsculas: %@. Conserva una copia e inténtalo de nuevo.",
        "fr": "Noms de pak en double différant uniquement par la casse : %@. Gardez un seul fichier et réessayez.",
        "it": "Nomi pak duplicati che differiscono solo per le maiuscole: %@. Mantieni una copia e riprova.",
        "pl": "Zduplikowane nazwy plików pak różniące się wielkością liter: %@. Zostaw jedną kopię i spróbuj ponownie.",
        "ru": "Найдены дубликаты pak-файлов, различающиеся только регистром: %@. Оставьте по одной копии и повторите.",
        "de": "Doppelte Pak-Namen, die sich nur in Groß-/Kleinschreibung unterscheiden: %@. Behalte eine Kopie und versuche es erneut.",
        "pt-BR": "Nomes de pak duplicados que diferem apenas em maiúsculas/minúsculas: %@. Mantenha uma cópia e tente novamente.",
        "cs": "Duplicitní názvy pak souborů lišící se jen velikostí písmen: %@. Ponechte jednu kopii a zkuste to znovu.",
        "hu": "Csak kis- és nagybetűben eltérő pak fájlok: %@. Tarts meg egy példányt, majd próbáld újra.",
        "tr": "Yalnızca büyük/küçük harf farkı olan yinelenen pak adları: %@. Tek bir kopya bırakıp tekrar deneyin.",
        "uk": "Знайдено дублікати pak-файлів, що відрізняються лише регістром: %@. Залиште по одній копії та повторіть.",
    },
    "onboarding.check_again": {
        "en": "I Added Files — Check Again",
        "es": "Ya añadí archivos — Comprobar de nuevo",
        "fr": "J'ai ajouté les fichiers — Vérifier",
        "it": "Ho aggiunto i file — Controlla di nuovo",
        "pl": "Dodałem pliki — Sprawdź ponownie",
        "ru": "Файлы добавлены — Проверить снова",
        "de": "Dateien hinzugefügt — Erneut prüfen",
        "pt-BR": "Adicionei os arquivos — Verificar novamente",
        "cs": "Přidal jsem soubory — Zkontrolovat znovu",
        "hu": "Hozzáadtam a fájlokat — Újraellenőrzés",
        "tr": "Dosyaları Ekledim — Tekrar Kontrol Et",
        "uk": "Файли додано — Перевірити знову",
    },
    "onboarding.choose_folder": {
        "en": "Choose Quake 4 Folder",
        "es": "Elegir carpeta de Quake 4",
        "fr": "Choisir le dossier Quake 4",
        "it": "Scegli cartella di Quake 4",
        "pl": "Wybierz folder Quake 4",
        "ru": "Выбрать папку Quake 4",
        "de": "Quake-4-Ordner auswählen",
        "pt-BR": "Escolher pasta do Quake 4",
        "cs": "Vybrat složku Quake 4",
        "hu": "Quake 4 mappa kiválasztása",
        "tr": "Quake 4 Klasörünü Seç",
        "uk": "Вибрати теку Quake 4",
    },
    "onboarding.copy_failed": {
        "en": "Could not copy game files into Documents/q4base.",
        "es": "No se pudieron copiar los archivos del juego en Documents/q4base.",
        "fr": "Impossible de copier les fichiers du jeu dans Documents/q4base.",
        "it": "Impossibile copiare i file di gioco in Documents/q4base.",
        "pl": "Nie udało się skopiować plików gry do Documents/q4base.",
        "ru": "Не удалось скопировать файлы игры в Documents/q4base.",
        "de": "Spieldateien konnten nicht nach Documents/q4base kopiert werden.",
        "pt-BR": "Não foi possível copiar os arquivos do jogo para Documents/q4base.",
        "cs": "Nepodařilo se zkopírovat soubory hry do Documents/q4base.",
        "hu": "Nem sikerült a játékfájlokat a Documents/q4base mappába másolni.",
        "tr": "Oyun dosyaları Documents/q4base klasörüne kopyalanamadı.",
        "uk": "Не вдалося скопіювати файли гри до Documents/q4base.",
    },
    "onboarding.copy_failed_file": {
        "en": "Copy failed on %@:\n%@",
        "es": "Error al copiar %@:\n%@",
        "fr": "Échec de copie sur %@ :\n%@",
        "it": "Copia non riuscita su %@:\n%@",
        "pl": "Błąd kopiowania %@:\n%@",
        "ru": "Ошибка копирования %@:\n%@",
        "de": "Kopieren von %@ fehlgeschlagen:\n%@",
        "pt-BR": "Falha ao copiar %@:\n%@",
        "cs": "Kopírování %@ selhalo:\n%@",
        "hu": "Másolási hiba (%@):\n%@",
        "tr": "%@ kopyalanamadı:\n%@",
        "uk": "Помилка копіювання %@:\n%@",
    },
    "onboarding.copying": {
        "en": "Copying %@\n%.1f of %.1f GB",
        "es": "Copiando %@\n%.1f de %.1f GB",
        "fr": "Copie de %@\n%.1f sur %.1f Go",
        "it": "Copia di %@\n%.1f di %.1f GB",
        "pl": "Kopiowanie %@\n%.1f z %.1f GB",
        "ru": "Копирование %@\n%.1f из %.1f ГБ",
        "de": "Kopiere %@\n%.1f von %.1f GB",
        "pt-BR": "Copiando %@\n%.1f de %.1f GB",
        "cs": "Kopírování %@\n%.1f z %.1f GB",
        "hu": "%@ másolása\n%.1f / %.1f GB",
        "tr": "%@ kopyalanıyor\n%.1f / %.1f GB",
        "uk": "Копіювання %@\n%.1f з %.1f ГБ",
    },
    "onboarding.empty": {
        "en": "No Quake 4 pak files found. Choose the folder containing pak001.pk4 through pak022.pk4 (usually q4base).",
        "es": "No se encontraron archivos pak de Quake 4. Elige la carpeta con pak001.pk4 a pak022.pk4 (normalmente q4base).",
        "fr": "Aucun fichier pak de Quake 4 trouvé. Choisissez le dossier contenant pak001.pk4 à pak022.pk4 (généralement q4base).",
        "it": "Nessun file pak di Quake 4 trovato. Scegli la cartella con pak001.pk4 fino a pak022.pk4 (di solito q4base).",
        "pl": "Nie znaleziono plików pak Quake 4. Wybierz folder zawierający pak001.pk4 do pak022.pk4 (zwykle q4base).",
        "ru": "Файлы pak от Quake 4 не найдены. Выберите папку с pak001.pk4 по pak022.pk4 (обычно q4base).",
        "de": "Keine Quake-4-Pak-Dateien gefunden. Wähle den Ordner mit pak001.pk4 bis pak022.pk4 (meist q4base).",
        "pt-BR": "Nenhum arquivo pak do Quake 4 encontrado. Escolha a pasta com pak001.pk4 até pak022.pk4 (normalmente q4base).",
        "cs": "Nebyly nalezeny žádné pak soubory Quake 4. Vyberte složku s pak001.pk4 až pak022.pk4 (obvykle q4base).",
        "hu": "Nem találhatók Quake 4 pak fájlok. Válaszd a pak001.pk4–pak022.pk4 fájlokat tartalmazó mappát (általában q4base).",
        "tr": "Quake 4 pak dosyası bulunamadı. pak001.pk4 ile pak022.pk4 arasındaki dosyaları içeren klasörü seçin (genellikle q4base).",
        "uk": "Файли pak від Quake 4 не знайдено. Виберіть теку з pak001.pk4 до pak022.pk4 (зазвичай q4base).",
    },
    "onboarding.incomplete": {
        "en": "Incomplete q4base: %d of %d required paks found. Missing: %@",
        "es": "q4base incompleto: se encontraron %d de %d paks obligatorios. Faltan: %@",
        "fr": "q4base incomplet : %d sur %d paks requis trouvés. Manquants : %@",
        "it": "q4base incompleto: trovati %d di %d pak richiesti. Mancanti: %@",
        "pl": "Niekompletny folder q4base: znaleziono %d z %d wymaganych paków. Brakuje: %@",
        "ru": "Неполная папка q4base: найдено %d из %d обязательных pak-файлов. Отсутствуют: %@",
        "de": "Unvollständiges q4base: %d von %d erforderlichen Paks gefunden. Es fehlen: %@",
        "pt-BR": "q4base incompleto: %d de %d paks obrigatórios encontrados. Faltando: %@",
        "cs": "Neúplné q4base: nalezeno %d z %d povinných paků. Chybí: %@",
        "hu": "Hiányos q4base: %d / %d kötelező pak található. Hiányzik: %@",
        "tr": "Eksik q4base: %d / %d gerekli pak dosyası bulundu. Eksik: %@",
        "uk": "Неповна тека q4base: знайдено %d із %d обов'язкових pak-файлів. Відсутні: %@",
    },
    "onboarding.intro": {
        "en": "openQ4 requires your own retail copy of Quake 4 (1.4.2).\n\nCopy your q4base folder into this app in the Files app, or tap below to import it.",
        "es": "openQ4 requiere tu propia copia comercial de Quake 4 (1.4.2).\n\nCopia tu carpeta q4base en esta app mediante Archivos o pulsa abajo para importarla.",
        "fr": "openQ4 nécessite votre propre copie officielle de Quake 4 (1.4.2).\n\nCopiez votre dossier q4base dans cette app via Fichiers, ou appuyez ci-dessous pour l'importer.",
        "it": "openQ4 richiede la tua copia originale di Quake 4 (1.4.2).\n\nCopia la cartella q4base in questa app tramite File oppure tocca qui sotto per importarla.",
        "pl": "openQ4 wymaga własnej oryginalnej kopii gry Quake 4 (1.4.2).\n\nSkopiuj folder q4base do tej aplikacji przez Pliki lub stuknij poniżej, aby go zaimportować.",
        "ru": "Для работы openQ4 требуется ваша лицензионная копия Quake 4 (1.4.2).\n\nСкопируйте папку q4base в это приложение через «Файлы» или нажмите ниже для импорта.",
        "de": "openQ4 benötigt deine eigene Vollversion von Quake 4 (1.4.2).\n\nKopiere den Ordner q4base über die Dateien-App hierher oder tippe unten zum Importieren.",
        "pt-BR": "O openQ4 requer sua própria cópia original de Quake 4 (1.4.2).\n\nCopie sua pasta q4base para este app pelo app Arquivos ou toque abaixo para importar.",
        "cs": "openQ4 vyžaduje vaši vlastní legální kopii Quake 4 (1.4.2).\n\nZkopírujte složku q4base do této aplikace přes Soubory nebo klepněte níže pro import.",
        "hu": "Az openQ4 használatához saját eredeti Quake 4 (1.4.2) példány szükséges.\n\nMásold a q4base mappát a Fájlok alkalmazással ebbe az appba, vagy koppints alább az importáláshoz.",
        "tr": "openQ4 kendi orijinal Quake 4 (1.4.2) kopyanızı gerektirir.\n\nq4base klasörünüzü Dosyalar uygulaması ile bu uygulamaya kopyalayın veya içe aktarmak için aşağıya dokunun.",
        "uk": "Для роботи openQ4 потрібна ваша ліцензійна копія Quake 4 (1.4.2).\n\nСкопіюйте теку q4base до цього застосунку через «Файли» або натисніть нижче для імпорту.",
    },
    "onboarding.low_space": {
        "en": "Not enough free storage. Importing needs %.1f GB and this device has %.1f GB free.",
        "es": "No hay suficiente espacio libre. La importación necesita %.1f GB y este dispositivo tiene %.1f GB libres.",
        "fr": "Espace libre insuffisant. L'importation nécessite %.1f Go et cet appareil dispose de %.1f Go libres.",
        "it": "Spazio libero insufficiente. L'importazione richiede %.1f GB e il dispositivo ha %.1f GB liberi.",
        "pl": "Za mało wolnego miejsca. Import wymaga %.1f GB, a na urządzeniu dostępne jest %.1f GB.",
        "ru": "Недостаточно свободного места. Для импорта требуется %.1f ГБ, а на устройстве свободно %.1f ГБ.",
        "de": "Nicht genug freier Speicher. Der Import benötigt %.1f GB, auf diesem Gerät sind %.1f GB frei.",
        "pt-BR": "Espaço livre insuficiente. A importação precisa de %.1f GB e este dispositivo tem %.1f GB livres.",
        "cs": "Nedostatek volného místa. Import vyžaduje %.1f GB a toto zařízení má volných %.1f GB.",
        "hu": "Nincs elég szabad tárhely. Az importáláshoz %.1f GB szükséges, és %.1f GB áll rendelkezésre.",
        "tr": "Yeterli boş alan yok. İçe aktarma için %.1f GB gerekiyor, bu cihazda %.1f GB boş alan var.",
        "uk": "Недостатньо вільного місця. Для імпорту потрібно %.1f ГБ, а на пристрої вільно %.1f ГБ.",
    },
    "onboarding.ready": {
        "en": "All 22 required Quake 4 1.4.2 paks found.",
        "es": "Se encontraron los 22 archivos pak obligatorios de Quake 4 1.4.2.",
        "fr": "Les 22 fichiers pak requis de Quake 4 1.4.2 ont été trouvés.",
        "it": "Trovati tutti i 22 file pak richiesti di Quake 4 1.4.2.",
        "pl": "Znaleziono wszystkie 22 wymagane pliki pak gry Quake 4 1.4.2.",
        "ru": "Найдены все 22 обязательных pak-файла Quake 4 1.4.2.",
        "de": "Alle 22 erforderlichen Quake-4-1.4.2-Paks wurden gefunden.",
        "pt-BR": "Todos os 22 arquivos pak obrigatórios do Quake 4 1.4.2 foram encontrados.",
        "cs": "Nalezeno všech 22 povinných pak souborů Quake 4 1.4.2.",
        "hu": "Mind a 22 kötelező Quake 4 1.4.2 pak fájl megtalálva.",
        "tr": "Gerekli 22 Quake 4 1.4.2 pak dosyasının tamamı bulundu.",
        "uk": "Знайдено всі 22 обов'язкові pak-файли Quake 4 1.4.2.",
    },
    "onboarding.ready_with_lang": {
        "en": "All 22 required Quake 4 1.4.2 paks and language archives found.",
        "es": "Se encontraron los 22 archivos pak obligatorios de Quake 4 1.4.2 y los paquetes de idioma.",
        "fr": "Les 22 fichiers pak requis de Quake 4 1.4.2 et les archives de langue ont été trouvés.",
        "it": "Trovati tutti i 22 file pak richiesti di Quake 4 1.4.2 e gli archivi lingua.",
        "pl": "Znaleziono wszystkie 22 wymagane pliki pak gry Quake 4 1.4.2 oraz pakiety językowe.",
        "ru": "Найдены все 22 обязательных pak-файла Quake 4 1.4.2 и языковые архивы.",
        "de": "Alle 22 erforderlichen Quake-4-1.4.2-Paks und Spracharchive wurden gefunden.",
        "pt-BR": "Todos os 22 arquivos pak obrigatórios do Quake 4 1.4.2 e os pacotes de idioma foram encontrados.",
        "cs": "Nalezeno všech 22 povinných pak souborů Quake 4 1.4.2 i jazykové archivy.",
        "hu": "Mind a 22 kötelező Quake 4 1.4.2 pak fájl és a nyelvi csomagok is megtalálva.",
        "tr": "Gerekli 22 Quake 4 1.4.2 pak dosyası ve dil arşivlerinin tamamı bulundu.",
        "uk": "Знайдено всі 22 обов'язкові pak-файли Quake 4 1.4.2 та мовні архіви.",
    },
    "onboarding.recovered_interrupted": {
        "en": "A previous interrupted import was cleaned up automatically. Choose your q4base folder again to import.",
        "es": "Se limpió automáticamente una importación interrumpida anterior. Elige tu carpeta q4base de nuevo.",
        "fr": "Une importation interrompue précédente a été nettoyée automatiquement. Choisissez à nouveau votre dossier q4base.",
        "it": "Un'importazione precedente interrotta è stata ripulita automaticamente. Scegli di nuovo la cartella q4base.",
        "pl": "Poprzedni przerwany import został automatycznie wyczyszczony. Wybierz ponownie folder q4base.",
        "ru": "Предыдущий прерванный импорт был автоматически очищен. Выберите папку q4base снова.",
        "de": "Ein zuvor unterbrochener Import wurde automatisch bereinigt. Wähle deinen q4base-Ordner erneut aus.",
        "pt-BR": "Uma importação interrompida anterior foi limpa automaticamente. Escolha sua pasta q4base novamente.",
        "cs": "Předchozí přerušený import byl automaticky vyčištěn. Zvolte složku q4base znovu.",
        "hu": "Az előző megszakított importálás automatikusan törölve lett. Válaszd ki újra a q4base mappát.",
        "tr": "Önceki kesintiye uğramış içe aktarma otomatik olarak temizlendi. q4base klasörünüzü tekrar seçin.",
        "uk": "Попередній перерваний імпорт автоматично очищено. Виберіть теку q4base ще раз.",
    },
    "onboarding.start": {
        "en": "Start openQ4", "es": "Iniciar openQ4", "fr": "Lancer openQ4", "it": "Avvia openQ4",
        "pl": "Uruchom openQ4", "ru": "Запустить openQ4", "de": "openQ4 starten", "pt-BR": "Iniciar openQ4",
        "cs": "Spustit openQ4", "hu": "openQ4 indítása", "tr": "openQ4 Başlat", "uk": "Запустити openQ4",
    },
    "onboarding.title": {
        "en": "openQ4", "es": "openQ4", "fr": "openQ4", "it": "openQ4",
        "pl": "openQ4", "ru": "openQ4", "de": "openQ4", "pt-BR": "openQ4",
        "cs": "openQ4", "hu": "openQ4", "tr": "openQ4", "uk": "openQ4",
    },
    "onboarding.unpatched": {
        "en": "Unpatched Quake 4 1.0 detected (%d of %d paks). Install the 1.4.2 patch (Steam and GOG include it). Missing: %@",
        "es": "Se detectó Quake 4 1.0 sin parchear (%d de %d paks). Instala el parche 1.4.2 (Steam y GOG lo incluyen). Faltan: %@",
        "fr": "Quake 4 1.0 non corrigé détecté (%d sur %d paks). Installez le patch 1.4.2 (inclus sur Steam et GOG). Manquants : %@",
        "it": "Rilevato Quake 4 1.0 senza patch (%d di %d pak). Installa la patch 1.4.2 (inclusa in Steam e GOG). Mancanti: %@",
        "pl": "Wykryto niezałatane Quake 4 1.0 (%d z %d paków). Zainstaluj aktualizację 1.4.2 (Steam i GOG ją zawierają). Brakuje: %@",
        "ru": "Обнаружен Quake 4 1.0 без патча (%d из %d pak-файлов). Установите патч 1.4.2 (версии Steam и GOG уже обновлены). Отсутствуют: %@",
        "de": "Ungepatchtes Quake 4 1.0 erkannt (%d von %d Paks). Installiere Patch 1.4.2 (Steam und GOG enthalten ihn). Es fehlen: %@",
        "pt-BR": "Quake 4 1.0 sem patch detectado (%d de %d paks). Instale o patch 1.4.2 (Steam e GOG já incluem). Faltando: %@",
        "cs": "Detekována neaktualizovaná verze Quake 4 1.0 (%d z %d paků). Nainstalujte patch 1.4.2 (Steam a GOG jej obsahují). Chybí: %@",
        "hu": "Javítatlan Quake 4 1.0 észlelve (%d / %d pak). Telepítsd az 1.4.2 javítást (a Steam és GOG verzió tartalmazza). Hiányzik: %@",
        "tr": "Yamasız Quake 4 1.0 algılandı (%d / %d pak). 1.4.2 yamasını yükleyin (Steam ve GOG sürümleri içerir). Eksik: %@",
        "uk": "Виявлено Quake 4 1.0 без патча (%d із %d pak-файлів). Встановіть патч 1.4.2 (версії Steam і GOG уже містять його). Відсутні: %@",
    },
    "settings.active_mod": {
        "en": "Active Mod", "es": "Mod activo", "fr": "Mod actif", "it": "Mod attivo",
        "pl": "Aktywny mod", "ru": "Активный мод", "de": "Aktiver Mod", "pt-BR": "Mod ativo",
        "cs": "Aktivní mod", "hu": "Aktív mod", "tr": "Etkin Mod", "uk": "Активний мод",
    },
    "settings.audio_mix": {
        "en": "Mix with Other App Audio",
        "es": "Mezclar con audio de otras apps",
        "fr": "Mixer avec l'audio d'autres apps",
        "it": "Mixa con l'audio di altre app",
        "pl": "Miksuj z dźwiękiem innych aplikacji",
        "ru": "Смешивать со звуком других приложений",
        "de": "Mit Audio anderer Apps mischen",
        "pt-BR": "Misturar com áudio de outros apps",
        "cs": "Míchat se zvukem ostatních aplikací",
        "hu": "Keverés más alkalmazások hangjával",
        "tr": "Diğer Uygulama Sesleriyle Karıştır",
        "uk": "Змішувати зі звуком інших застосунків",
    },
    "settings.cancel": {
        "en": "Cancel", "es": "Cancelar", "fr": "Annuler", "it": "Annulla",
        "pl": "Anuluj", "ru": "Отмена", "de": "Abbrechen", "pt-BR": "Cancelar",
        "cs": "Zrušit", "hu": "Mégse", "tr": "İptal", "uk": "Скасувати",
    },
    "settings.compact_fps": {
        "en": "Compact FPS Counter",
        "es": "Contador de FPS compacto",
        "fr": "Compteur FPS compact",
        "it": "Contatore FPS compatto",
        "pl": "Kompaktowy licznik FPS",
        "ru": "Компактный счётчик FPS",
        "de": "Kompakter FPS-Zähler",
        "pt-BR": "Contador de FPS compacto",
        "cs": "Kompaktní počítadlo FPS",
        "hu": "Kompakt FPS számláló",
        "tr": "Kompakt FPS Sayacı",
        "uk": "Компактний лічильник FPS",
    },
    "settings.connect": {
        "en": "Connect", "es": "Conectar", "fr": "Connexion", "it": "Connetti",
        "pl": "Połącz", "ru": "Подключиться", "de": "Verbinden", "pt-BR": "Conectar",
        "cs": "Připojit", "hu": "Csatlakozás", "tr": "Bağlan", "uk": "Підключитися",
    },
    "settings.direct_connect": {
        "en": "Direct Connect", "es": "Conexión directa", "fr": "Connexion directe", "it": "Connessione diretta",
        "pl": "Połączenie bezpośrednie", "ru": "Прямое подключение", "de": "Direktverbindung", "pt-BR": "Conexão direta",
        "cs": "Přímé připojení", "hu": "Közvetlen csatlakozás", "tr": "Doğrudan Bağlan", "uk": "Пряме підключення",
    },
    "settings.direct_connect_prompt": {
        "en": "Enter a Quake 4 server address (host or host:port).",
        "es": "Introduce una dirección de servidor Quake 4 (host o host:puerto).",
        "fr": "Saisissez une adresse de serveur Quake 4 (hôte ou hôte:port).",
        "it": "Inserisci un indirizzo server Quake 4 (host o host:porta).",
        "pl": "Wpisz adres serwera Quake 4 (host lub host:port).",
        "ru": "Введите адрес сервера Quake 4 (хост или хост:порт).",
        "de": "Gib eine Quake-4-Serveradresse ein (Host oder Host:Port).",
        "pt-BR": "Digite um endereço de servidor Quake 4 (host ou host:porta).",
        "cs": "Zadejte adresu serveru Quake 4 (hostitel nebo hostitel:port).",
        "hu": "Add meg a Quake 4 szerver címét (cím vagy cím:port).",
        "tr": "Bir Quake 4 sunucu adresi girin (ana bilgisayar veya adres:bağlantı noktası).",
        "uk": "Введіть адресу сервера Quake 4 (хост або хост:порт).",
    },
    "settings.done": {
        "en": "Done", "es": "Listo", "fr": "Terminé", "it": "Fine",
        "pl": "Gotowe", "ru": "Готово", "de": "Fertig", "pt-BR": "Concluir",
        "cs": "Hotovo", "hu": "Kész", "tr": "Bitti", "uk": "Готово",
    },
    "settings.gyro_aim": {
        "en": "Gyro Aim", "es": "Apuntado giroscópico", "fr": "Visée gyroscopique", "it": "Mira giroscopica",
        "pl": "Celowanie żyroskopem", "ru": "Прицеливание гироскопом", "de": "Gyro-Zielen", "pt-BR": "Mira por giroscópio",
        "cs": "Míření gyroskopem", "hu": "Giroszkópos célzás", "tr": "Jiroskop Nişanı", "uk": "Прицілювання гіроскопом",
    },
    "settings.invert_y": {
        "en": "Invert Look Y", "es": "Invertir eje Y", "fr": "Inverser l'axe Y", "it": "Inverti asse Y",
        "pl": "Odwróć oś Y", "ru": "Инверсия оси Y", "de": "Y-Achse invertieren", "pt-BR": "Inverter eixo Y",
        "cs": "Invertovat osu Y", "hu": "Y tengely megfordítása", "tr": "Y Eksenini Ters Çevir", "uk": "Інверсія осі Y",
    },
    "settings.render_scale": {
        "en": "Render Resolution", "es": "Resolución de renderizado", "fr": "Résolution de rendu", "it": "Risoluzione di rendering",
        "pl": "Rozdzielczość renderowania", "ru": "Масштаб рендеринга", "de": "Render-Auflösung", "pt-BR": "Resolução de renderização",
        "cs": "Rozlišení vykreslování", "hu": "Renderelési felbontás", "tr": "İşleme Çözünürlüğü", "uk": "Масштаб рендерингу",
    },
    "settings.section.controls": {
        "en": "Controls", "es": "Controles", "fr": "Commandes", "it": "Comandi",
        "pl": "Sterowanie", "ru": "Управление", "de": "Steuerung", "pt-BR": "Controles",
        "cs": "Ovládání", "hu": "Vezérlés", "tr": "Kontroller", "uk": "Керування",
    },
    "settings.section.display_audio": {
        "en": "Display & Audio", "es": "Pantalla y sonido", "fr": "Affichage et audio", "it": "Schermo e audio",
        "pl": "Obraz i dźwięk", "ru": "Экран и звук", "de": "Anzeige & Audio", "pt-BR": "Tela e áudio",
        "cs": "Obraz a zvuk", "hu": "Kijelző és hang", "tr": "Ekran ve Ses", "uk": "Екран і звук",
    },
    "settings.section.mods": {
        "en": "Mods", "es": "Mods", "fr": "Mods", "it": "Mod",
        "pl": "Mody", "ru": "Моды", "de": "Mods", "pt-BR": "Mods",
        "cs": "Mody", "hu": "Modok", "tr": "Modlar", "uk": "Моди",
    },
    "settings.section.multiplayer": {
        "en": "Multiplayer", "es": "Multijugador", "fr": "Multijoueur", "it": "Multigiocatore",
        "pl": "Wieloosobowa", "ru": "Сетевая игра", "de": "Mehrspieler", "pt-BR": "Multijogador",
        "cs": "Hra více hráčů", "hu": "Többjátékos", "tr": "Çok Oyunculu", "uk": "Мережева гра",
    },
    "settings.title": {
        "en": "openQ4 Settings", "es": "Ajustes de openQ4", "fr": "Réglages openQ4", "it": "Impostazioni openQ4",
        "pl": "Ustawienia openQ4", "ru": "Настройки openQ4", "de": "openQ4-Einstellungen", "pt-BR": "Ajustes do openQ4",
        "cs": "Nastavení openQ4", "hu": "openQ4 beállítások", "tr": "openQ4 Ayarları", "uk": "Налаштування openQ4",
    },
    "settings.touch_always_show": {
        "en": "Always Show Touch Controls",
        "es": "Mostrar siempre controles táctiles",
        "fr": "Toujours afficher les commandes tactiles",
        "it": "Mostra sempre i comandi touch",
        "pl": "Zawsze pokazuj sterowanie dotykowe",
        "ru": "Всегда показывать сенсорное управление",
        "de": "Touch-Steuerung immer anzeigen",
        "pt-BR": "Sempre mostrar controles por toque",
        "cs": "Vždy zobrazovat dotykové ovládání",
        "hu": "Érintővezérlés mindig látható",
        "tr": "Dokunmatik Kontrolleri Her Zaman Göster",
        "uk": "Завжди показувати сенсорне керування",
    },
    "settings.touch_sensitivity": {
        "en": "Touch Look Sensitivity",
        "es": "Sensibilidad táctil",
        "fr": "Sensibilité tactile",
        "it": "Sensibilità touch",
        "pl": "Czułość rozglądania dotykiem",
        "ru": "Чувствительность сенсора",
        "de": "Touch-Empfindlichkeit",
        "pt-BR": "Sensibilidade de toque",
        "cs": "Citlivost dotykového rozhlížení",
        "hu": "Érintési érzékenység",
        "tr": "Dokunmatik Bakış Hassasiyeti",
        "uk": "Чутливість сенсора",
    },
    "touch.crouch": {
        "en": "CROUCH", "es": "AGACHAR", "fr": "BAISSER", "it": "ACC.",
        "pl": "KUC", "ru": "ПРИС.", "de": "DUCKEN", "pt-BR": "AGACH.",
        "cs": "DŘEP", "hu": "GUGGOL", "tr": "EĞİL", "uk": "ПРИС.",
    },
    "touch.fire": {
        "en": "FIRE", "es": "FUEGO", "fr": "TIR", "it": "FUOCO",
        "pl": "STRZAŁ", "ru": "ОГОНЬ", "de": "FEUER", "pt-BR": "FOGO",
        "cs": "PALBA", "hu": "TŰZ", "tr": "ATEŞ", "uk": "ВОГОНЬ",
    },
    "touch.jump": {
        "en": "JUMP", "es": "SALTAR", "fr": "SAUT", "it": "SALTA",
        "pl": "SKOK", "ru": "ПРЫЖОК", "de": "SPRING", "pt-BR": "PULAR",
        "cs": "SKOK", "hu": "UGRÁS", "tr": "ZIPLA", "uk": "СТРИБ.",
    },
    "touch.reload": {
        "en": "RELOAD", "es": "RECARG.", "fr": "RECH.", "it": "RICAR.",
        "pl": "PRZEŁ.", "ru": "ПЕРЕЗ.", "de": "LADEN", "pt-BR": "RECAR.",
        "cs": "NABÍT", "hu": "TÖLTÉS", "tr": "DOLDUR", "uk": "ПЕРЕЗ.",
    },
    "touch.weapons": {
        "en": "WEAPONS", "es": "ARMAS", "fr": "ARMES", "it": "ARMI",
        "pl": "BROŃ", "ru": "ОРУЖИЕ", "de": "WAFFEN", "pt-BR": "ARMAS",
        "cs": "ZBRANĚ", "hu": "FEGYVER", "tr": "SİLAH", "uk": "ЗБРОЯ",
    },
    "touch.zoom": {
        "en": "ZOOM", "es": "ZOOM", "fr": "ZOOM", "it": "ZOOM",
        "pl": "ZOOM", "ru": "ЗУМ", "de": "ZOOM", "pt-BR": "ZOOM",
        "cs": "ZOOM", "hu": "ZOOM", "tr": "YAKIN.", "uk": "ЗУМ",
    },
    "vision3d.enter": {
        "en": "3D", "es": "3D", "fr": "3D", "it": "3D",
        "pl": "3D", "ru": "3D", "de": "3D", "pt-BR": "3D",
        "cs": "3D", "hu": "3D", "tr": "3D", "uk": "3D",
    },
    "vision3d.exit": {
        "en": "Exit", "es": "Salir", "fr": "Quitter", "it": "Esci",
        "pl": "Wyjdź", "ru": "Выход", "de": "Beenden", "pt-BR": "Sair",
        "cs": "Ukončit", "hu": "Kilépés", "tr": "Çıkış", "uk": "Вихід",
    },
    "vision3d.playing_in_3d": {
        "en": "Playing in 3D", "es": "Jugando en 3D", "fr": "Jeu en 3D", "it": "In gioco in 3D",
        "pl": "Gra w 3D", "ru": "Игра в 3D", "de": "Spielen in 3D", "pt-BR": "Jogando em 3D",
        "cs": "Hraní ve 3D", "hu": "Játék 3D-ben", "tr": "3D Oynanıyor", "uk": "Гра у 3D",
    },
}


def escape_strings_value(value: str) -> str:
    return value.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")


def render_strings_file(mapping: dict[str, str], header_comment: str) -> str:
    lines = [f"/* {header_comment} */"]
    for key in sorted(mapping):
        lines.append(f'"{escape_strings_value(key)}" = "{escape_strings_value(mapping[key])}";')
    return "\n".join(lines) + "\n"


def sync_all(check_only: bool) -> int:
    drift = 0
    for locale in LOCALES:
        lproj = RESOURCES_DIR / f"{locale}.lproj"
        loc_map = {key: per_locale[locale] for key, per_locale in LOCALIZABLE_STRINGS.items()}
        loc_content = render_strings_file(
            loc_map,
            f"Generated by tools/build/sync_apple_localization.py ({locale}) — do not hand-edit.",
        )
        plist_content = render_strings_file(
            INFO_PLIST_STRINGS[locale],
            f"Generated by tools/build/sync_apple_localization.py ({locale}) — InfoPlist strings.",
        )
        for filename, expected in (
            ("Localizable.strings", loc_content),
            ("InfoPlist.strings", plist_content),
        ):
            target = lproj / filename
            if check_only:
                if not target.is_file() or target.read_text(encoding="utf-8") != expected:
                    print(f"DRIFT: {target.relative_to(REPO_ROOT)}", file=sys.stderr)
                    drift += 1
            else:
                lproj.mkdir(parents=True, exist_ok=True)
                target.write_text(expected, encoding="utf-8", newline="\n")

    if check_only:
        if drift:
            print(f"sync_apple_localization: {drift} file(s) out of sync", file=sys.stderr)
            return 1
        print(f"sync_apple_localization: ok ({len(LOCALES)} locales x 2 files)")
    else:
        print(f"sync_apple_localization: wrote {len(LOCALES)} locales ({len(LOCALIZABLE_STRINGS)} keys each)")
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Sync mobile/apple/Resources/*.lproj files.")
    parser.add_argument("--check", action="store_true", help="Verify generated files without modifying them.")
    args = parser.parse_args(argv)
    return sync_all(check_only=args.check)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
