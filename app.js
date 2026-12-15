
import { initializeApp } from "https://www.gstatic.com/firebasejs/12.7.0/firebase-app.js";

import {
  getDatabase,
  ref,
  onValue,
  set
} from "https://www.gstatic.com/firebasejs/12.7.0/firebase-database.js";

import {
  getAuth,
  signInAnonymously,
  onAuthStateChanged
} from "https://www.gstatic.com/firebasejs/12.7.0/firebase-auth.js";

// ==========================================
// FIREBASE CONFIGURATION - VENUS
// ==========================================

const firebaseConfig = {
  apiKey: "AIzaSyD69UthfpO3blXr-bkYJ4f-vK9CiZDSsR8",
  authDomain: "venusjean-253b5.firebaseapp.com",
  databaseURL: "https://venusjean-253b5-default-rtdb.europe-west1.firebasedatabase.app",
  projectId: "venusjean-253b5",
  storageBucket: "venusjean-253b5.firebasestorage.app",
  messagingSenderId: "363163389168",
  appId: "1:363163389168:web:25db157498b3a917e5c635",
  measurementId: "G-6YSNGE4KBQ"
};

const app = initializeApp(firebaseConfig);
const database = getDatabase(app);
const auth = getAuth(app);

// ==========================================
// FIREBASE REFERENCES
// ==========================================

const sensorRef = ref(database, "ESP32_Data");

const led1ControlRef = ref(database, "LED_Control/LED1");
const led2ControlRef = ref(database, "LED_Control/LED2");

const led1StatusRef = ref(database, "LED_Status/LED1");
const led2StatusRef = ref(database, "LED_Status/LED2");

const motionRef = ref(database, "Motion_Status/detected");

const emailSettingsRef = ref(database, "emailSettings");

// ==========================================
// SYSTEM VARIABLES
// ==========================================

let allReadings = [];
let sensorChart = null;

let manualLedStates = {
  1: false,
  2: false
};

let actualLedStates = {
  1: false,
  2: false
};

let motionDetected = false;
let authReady = false;
let monitoringInitialized = false;
let settingsLoaded = false;

// ==========================================
// HTML ELEMENTS
// ==========================================

const $ = id => document.getElementById(id);

const temperatureElement = $("temperatureValue");
const humidityElement = $("humidityValue");

const connectionDot = $("connectionDot");
const connectionText = $("connectionText");

const historyTable = $("historyTableBody");

const graphDate = $("graphDate");
const historyDate = $("historyDate");

// ==========================================
// CONNECTION DISPLAY
// ==========================================

function setConnection(connected, message) {
  connectionDot.classList.toggle("connected", connected);
  connectionText.textContent = message;
}

// ==========================================
// CLOCK
// ==========================================

function updateClock() {
  const now = new Date();

  $("currentDate").textContent =
    now.toLocaleDateString("en-PH", {
      weekday: "long",
      year: "numeric",
      month: "long",
      day: "numeric",
      timeZone: "Asia/Manila"
    });

  $("currentTime").textContent =
    now.toLocaleTimeString("en-PH", {
      hour12: false,
      timeZone: "Asia/Manila"
    });
}

updateClock();
setInterval(updateClock, 1000);

// ==========================================
// FIREBASE AUTHENTICATION
// ==========================================

onAuthStateChanged(auth, user => {

  if (user) {
    authReady = true;

    setConnection(true, "Connected to Firebase");

    initializeMonitoring();

  } else {

    authReady = false;

    setConnection(false, "Authenticating...");

    signInAnonymously(auth).catch(error => {

      console.error("[AUTH ERROR]", error);

      setConnection(false, "Authentication failed");
    });
  }
});

// ==========================================
// INITIALIZE MONITORING
// ==========================================

function initializeMonitoring() {

  if (monitoringInitialized) return;

  monitoringInitialized = true;

  // SENSOR DATA

  onValue(sensorRef, snapshot => {

    allReadings = flattenReadings(snapshot.val());

    setConnection(true, "Connected to Firebase");

    if (allReadings.length) {

      const latest = allReadings[allReadings.length - 1];

      temperatureElement.textContent =
        latest.temperature.toFixed(1);

      humidityElement.textContent =
        latest.humidity.toFixed(1);

      $("temperatureStatus").textContent =
        "Latest recorded temperature";

      $("humidityStatus").textContent =
        "Latest recorded humidity";

      if (!graphDate.value) {
        graphDate.value = latest.date;
      }

      if (!historyDate.value) {
        historyDate.value = latest.date;
      }

      renderGraph();
      renderHistory();

    } else {

      temperatureElement.textContent = "--";
      humidityElement.textContent = "--";

      $("temperatureStatus").textContent =
        "No sensor records available.";

      $("humidityStatus").textContent =
        "No sensor records available.";

      historyTable.innerHTML =
        '<tr><td colspan="3">No sensor records found.</td></tr>';

      renderGraph();
    }

  }, error => {

    console.error("[SENSOR ERROR]", error);

    setConnection(false, "Firebase connection error");
  });

  // LED MANUAL SETTINGS

  onValue(led1ControlRef, snapshot => {

    manualLedStates[1] = snapshot.val() === true;

    updateLedDisplay(1);
  });

  onValue(led2ControlRef, snapshot => {

    manualLedStates[2] = snapshot.val() === true;

    updateLedDisplay(2);
  });

  // ACTUAL LED STATUS

  onValue(led1StatusRef, snapshot => {

    actualLedStates[1] = snapshot.val() === true;

    updateLedDisplay(1);
  });

  onValue(led2StatusRef, snapshot => {

    actualLedStates[2] = snapshot.val() === true;

    updateLedDisplay(2);
  });

  // PIR MOTION STATUS

  onValue(motionRef, snapshot => {

    motionDetected = snapshot.val() === true;

    updateMotionDisplay();
  });

  // EMAIL SETTINGS

  onValue(emailSettingsRef, snapshot => {

    const settings = snapshot.val() || {};

    settingsLoaded = true;

    $("emailEnabled").checked =
      settings.emailEnabled === true;

    $("motionAlertEnabled").checked =
      settings.motionAlertEnabled !== false;

    $("recipientEmail").value =
      settings.recipientEmail || "";

    $("temperatureLow").value =
      settings.temperatureLow ?? 20;

    $("temperatureHigh").value =
      settings.temperatureHigh ?? 35;

    $("humidityLow").value =
      settings.humidityLow ?? 30;

    $("humidityHigh").value =
      settings.humidityHigh ?? 80;

    $("emailSettingsStatus").textContent =
      "Email settings loaded from Firebase.";

  }, error => {

    console.error("[EMAIL SETTINGS ERROR]", error);

    $("emailSettingsStatus").textContent =
      "Unable to load email settings.";
  });
}

// ==========================================
// FLATTEN FIREBASE SENSOR DATA
// ==========================================

function flattenReadings(data) {

  const readings = [];

  if (!data || typeof data !== "object") {
    return readings;
  }

  Object.entries(data).forEach(([date, times]) => {

    if (!times || typeof times !== "object") return;

    Object.entries(times).forEach(([time, value]) => {

      if (
        value &&
        typeof value.temperature === "number" &&
        typeof value.humidity === "number"
      ) {

        readings.push({
          date,
          time,
          temperature: value.temperature,
          humidity: value.humidity
        });
      }
    });
  });

  readings.sort((a, b) =>
    (a.date + " " + a.time).localeCompare(
      b.date + " " + b.time
    )
  );

  return readings;
}

// ==========================================
// SENSOR GRAPH
// ==========================================

function renderGraph() {

  if (!graphDate || !$("sensorChart")) return;

  const records = allReadings.filter(
    item => item.date === graphDate.value
  );

  const ctx = $("sensorChart").getContext("2d");

  if (sensorChart) {
    sensorChart.destroy();
  }

  sensorChart = new Chart(ctx, {

    type: "line",

    data: {

      labels: records.map(item => item.time),

      datasets: [

        {
          label: "Temperature (°C)",

          data: records.map(item => item.temperature),

          borderColor: "#5ee7ff",

          backgroundColor: "rgba(94,231,255,0.12)",

          borderWidth: 2,

          tension: 0.3
        },

        {
          label: "Humidity (%)",

          data: records.map(item => item.humidity),

          borderColor: "#7774ff",

          backgroundColor: "rgba(119,116,255,0.12)",

          borderWidth: 2,

          tension: 0.3
        }

      ]
    },

    options: {

      responsive: true,

      maintainAspectRatio: false,

      interaction: {
        intersect: false,
        mode: "index"
      },

      plugins: {

        legend: {
          labels: {
            color: "#f5f7ff"
          }
        }

      },

      scales: {

        x: {
          ticks: {
            color: "#8f98b3"
          },
          grid: {
            color: "rgba(255,255,255,.05)"
          }
        },

        y: {
          beginAtZero: false,
          ticks: {
            color: "#8f98b3"
          },
          grid: {
            color: "rgba(255,255,255,.05)"
          }
        }

      }
    }
  });
}

// ==========================================
// SENSOR HISTORY
// ==========================================

function renderHistory() {

  if (!historyDate || !historyTable) return;

  const records = allReadings.filter(
    item => item.date === historyDate.value
  );

  $("recordCount").textContent =
    records.length + " records";

  if (!records.length) {

    historyTable.innerHTML =
      '<tr><td colspan="3">No records for this date.</td></tr>';

    return;
  }

  historyTable.innerHTML = records.slice().reverse().map(item => {

    const row = document.createElement("tr");

    [item.time, item.temperature.toFixed(1), item.humidity.toFixed(1)]
      .forEach(value => {
        const cell = document.createElement("td");
        cell.textContent = value;
        row.appendChild(cell);
      });

    return row.outerHTML;

  }).join("");
}

graphDate.addEventListener("change", renderGraph);
historyDate.addEventListener("change", renderHistory);

// ==========================================
// HISTORY TOGGLE
// ==========================================

$("toggleHistory").addEventListener("click", () => {

  const history = $("historyContent");

  const hidden = history.classList.toggle("hidden");

  $("toggleHistory").textContent =
    hidden ? "SHOW HISTORY" : "HIDE HISTORY";
});

// ==========================================
// MOTION DISPLAY
// ==========================================

function updateMotionDisplay() {

  const card = $("motionCard");

  const status = $("motionValue");

  const description = $("motionDescription");

  card.classList.toggle("motion-detected", motionDetected);

  if (motionDetected) {

    status.textContent = "MOTION DETECTED";

    description.textContent =
      "Movement detected. Both LEDs are automatically ON.";

  } else {

    status.textContent = "NO MOTION";

    description.textContent =
      "The area is currently clear.";

  }
}

// ==========================================
// LED DISPLAY
// ==========================================

function updateLedDisplay(number) {

  const actual = actualLedStates[number];

  const manual = manualLedStates[number];

  const status = $("led" + number + "Status");

  const card = $("led" + number + "Card");

  const manualLabel = $("led" + number + "Manual");

  status.textContent = actual ? "ON" : "OFF";

  card.classList.toggle("is-on", actual);

  manualLabel.textContent =
    "Manual Setting: " + (manual ? "ON" : "OFF");
}

// ==========================================
// MANUAL LED CONTROL
// ==========================================

async function toggleLed(number, state) {

  if (!authReady) {

    $("ledMessage").textContent =
      "Please wait for Firebase connection.";

    return;
  }

  if (number !== 1 && number !== 2) return;

  const buttonGroup = document.querySelectorAll(
    "#led" + number + "Card button"
  );

  buttonGroup.forEach(button => button.disabled = true);

  $("ledMessage").textContent =
    "Sending LED command...";

  try {

    const controlRef = ref(
      database,
      "LED_Control/LED" + number
    );

    await set(controlRef, state);

    $("ledMessage").textContent =
      "LED " + number +
      " manual setting updated to " +
      (state ? "ON" : "OFF") + ".";

  } catch (error) {

    console.error("[LED ERROR]", error);

    $("ledMessage").textContent =
      "Unable to update LED. Check Firebase connection.";

  } finally {

    buttonGroup.forEach(button => button.disabled = false);
  }
}

window.toggleLed = toggleLed;

// ==========================================
// SAVE EMAIL SETTINGS
// ==========================================

async function saveEmailSettings() {

  const status = $("emailSettingsStatus");

  const saveButton = $("saveEmailSettings");

  if (!authReady || !settingsLoaded) {

    status.textContent =
      "Please wait for Firebase settings to load.";

    return;
  }

  const recipientEmail =
    $("recipientEmail").value.trim();

  const temperatureLow =
    Number($("temperatureLow").value);

  const temperatureHigh =
    Number($("temperatureHigh").value);

  const humidityLow =
    Number($("humidityLow").value);

  const humidityHigh =
    Number($("humidityHigh").value);

  if (
    !Number.isFinite(temperatureLow) ||
    !Number.isFinite(temperatureHigh) ||
    !Number.isFinite(humidityLow) ||
    !Number.isFinite(humidityHigh)
  ) {

    status.textContent =
      "Please enter valid threshold numbers.";

    return;
  }

  if (temperatureLow >= temperatureHigh) {

    status.textContent =
      "Temperature Low must be lower than Temperature High.";

    return;
  }

  if (
    humidityLow < 0 ||
    humidityHigh > 100 ||
    humidityLow >= humidityHigh
  ) {

    status.textContent =
      "Humidity must be 0–100 and Low must be lower than High.";

    return;
  }

  if (
    $("emailEnabled").checked &&
    (!recipientEmail ||
    !/^[^\s@]+@[^\s@]+\.[^\s@]+$/.test(recipientEmail))
  ) {

    status.textContent =
      "Enter a valid recipient email address.";

    return;
  }

  const settings = {

    emailEnabled: $("emailEnabled").checked,

    motionAlertEnabled: $("motionAlertEnabled").checked,

    recipientEmail,

    temperatureLow,

    temperatureHigh,

    humidityLow,

    humidityHigh
  };

  saveButton.disabled = true;

  status.textContent = "Saving settings...";

  try {

    await set(emailSettingsRef, settings);

    status.textContent =
      "Email settings successfully saved to Firebase.";

  } catch (error) {

    console.error("[SAVE SETTINGS ERROR]", error);

    status.textContent =
      "Unable to save settings. Check Firebase rules.";

  } finally {

    saveButton.disabled = false;
  }
}

window.saveEmailSettings = saveEmailSettings;

console.log("[SYSTEM] Venus Activity 8 Loaded.");
