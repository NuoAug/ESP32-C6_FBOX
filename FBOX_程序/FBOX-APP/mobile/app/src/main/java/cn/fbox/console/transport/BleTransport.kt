@file:Suppress("MissingPermission")
package cn.fbox.console.transport

import android.bluetooth.*
import android.bluetooth.le.*
import android.content.*
import android.os.Build
import android.os.ParcelUuid
import kotlinx.coroutines.*
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import java.util.UUID
import java.util.concurrent.ConcurrentHashMap

/** Android GATT adapter. Public methods are called after runtime permissions are granted.
 * One operation runs at a time; callbacks complete deferred results, never touch UI.
 * Pairing uses Android's system dialog and OS bond store, not an app password database.
 */
class BleTransport(private val context: Context, private val receive: (ByteArray) -> Unit,
                   private val disconnected: () -> Unit) {
    companion object {
        val SERVICE: UUID = UUID.fromString("fbb00001-6a50-4f42-8a21-65b079080001")
        val RX: UUID = UUID.fromString("fbb00002-6a50-4f42-8a21-65b079080001")
        val TX: UUID = UUID.fromString("fbb00003-6a50-4f42-8a21-65b079080001")
        private val CCCD = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
    }
    private val adapter = context.getSystemService(BluetoothManager::class.java).adapter
    private var gatt: BluetoothGatt? = null
    private var rx: BluetoothGattCharacteristic? = null
    private var connection = CompletableDeferred<Unit>()
    private var operation = CompletableDeferred<Unit>()
    private val gate = Mutex()
    private var closing = false

    /** Returns only devices advertising FBOX's service; scan always stops after six seconds. */
    suspend fun scan(): List<BluetoothDevice> {
        check(adapter?.isEnabled == true) { "请先开启手机蓝牙" }
        val found = ConcurrentHashMap<String, BluetoothDevice>()
        var scanError: Int? = null
        val callback = object : ScanCallback() {
            override fun onScanResult(type: Int, result: ScanResult) { found[result.device.address] = result.device }
            override fun onScanFailed(code: Int) { scanError = code }
        }
        val scanner = adapter.bluetoothLeScanner ?: error("蓝牙扫描不可用")
        try {
            scanner.startScan(listOf(ScanFilter.Builder().setServiceUuid(ParcelUuid(SERVICE)).build()),
                ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(), callback)
            delay(6_000)
            check(scanError == null) { "蓝牙扫描失败：$scanError" }
            return found.values.sortedBy { it.name ?: it.address }
        } finally { scanner.stopScan(callback) }
    }

    private val callbacks = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(value: BluetoothGatt, status: Int, state: Int) {
            if (status == BluetoothGatt.GATT_SUCCESS && state == BluetoothProfile.STATE_CONNECTED) connection.complete(Unit)
            else if (state == BluetoothProfile.STATE_DISCONNECTED || status != BluetoothGatt.GATT_SUCCESS) {
                val error = IllegalStateException("蓝牙连接断开（状态 $status）")
                connection.completeExceptionally(error); operation.completeExceptionally(error)
                if (!closing) disconnected()
            }
        }
        override fun onServicesDiscovered(value: BluetoothGatt, status: Int) = complete(status)
        override fun onDescriptorWrite(value: BluetoothGatt, descriptor: BluetoothGattDescriptor, status: Int) = complete(status)
        override fun onCharacteristicWrite(value: BluetoothGatt, characteristic: BluetoothGattCharacteristic, status: Int) = complete(status)
        override fun onCharacteristicChanged(value: BluetoothGatt, characteristic: BluetoothGattCharacteristic, bytes: ByteArray) {
            if (characteristic.uuid == TX) receive(bytes)
        }
        @Deprecated("Legacy Android callback")
        override fun onCharacteristicChanged(value: BluetoothGatt, characteristic: BluetoothGattCharacteristic) {
            if (Build.VERSION.SDK_INT < 33 && characteristic.uuid == TX) receive(characteristic.value ?: byteArrayOf())
        }
    }

    private fun complete(status: Int) {
        if (status == BluetoothGatt.GATT_SUCCESS) operation.complete(Unit)
        else operation.completeExceptionally(IllegalStateException("GATT 操作失败：$status"))
    }

    private suspend fun perform(start: () -> Boolean) {
        operation = CompletableDeferred()
        check(start()) { "系统未接受蓝牙操作" }
        try { withTimeout(10_000) { operation.await() } }
        catch (error: Throwable) {
            // A late GATT callback must never complete a subsequent operation.
            close()
            disconnected()
            throw error
        }
    }

    /** Connect, complete OS pairing, discover services, then subscribe. Deadline allows PIN entry. */
    suspend fun connect(device: BluetoothDevice) = gate.withLock {
        close()
        closing = false
        connection = CompletableDeferred()
        try {
            gatt = device.connectGatt(context, false, callbacks, BluetoothDevice.TRANSPORT_LE)
            withTimeout(20_000) { connection.await() }
            pair(device)
            val current = gatt ?: error("连接已断开")
            perform { current.discoverServices() }
            val service = current.getService(SERVICE) ?: error("设备没有 FBOX 服务")
            rx = service.getCharacteristic(RX) ?: error("缺少控制通道")
            val tx = service.getCharacteristic(TX) ?: error("缺少通知通道")
            check(current.setCharacteristicNotification(tx, true))
            val descriptor = tx.getDescriptor(CCCD) ?: error("缺少通知描述符")
            perform {
                if (Build.VERSION.SDK_INT >= 33) current.writeDescriptor(descriptor, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) == BluetoothStatusCodes.SUCCESS
                else { descriptor.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE; current.writeDescriptor(descriptor) }
            }
        } catch (error: Throwable) { close(); throw error }
    }

    private suspend fun pair(device: BluetoothDevice) {
        if (device.bondState == BluetoothDevice.BOND_BONDED) return
        val bonded = CompletableDeferred<Unit>()
        val receiver = object : BroadcastReceiver() {
            override fun onReceive(context: Context, intent: Intent) {
                val changed = if (Build.VERSION.SDK_INT >= 33) intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java)
                              else @Suppress("DEPRECATION") intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE)
                if (changed?.address != device.address) return
                when (intent.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, BluetoothDevice.BOND_NONE)) {
                    BluetoothDevice.BOND_BONDED -> bonded.complete(Unit)
                    BluetoothDevice.BOND_NONE -> bonded.completeExceptionally(IllegalStateException("配对被取消或失败"))
                }
            }
        }
        val filter = IntentFilter(BluetoothDevice.ACTION_BOND_STATE_CHANGED)
        // Bluetooth broadcasts originate in the privileged Bluetooth process, not this app.
        if (Build.VERSION.SDK_INT >= 33) context.registerReceiver(receiver, filter, Context.RECEIVER_EXPORTED)
        else context.registerReceiver(receiver, filter)
        try {
            if (device.bondState == BluetoothDevice.BOND_BONDED) return
            if (device.bondState != BluetoothDevice.BOND_BONDING) check(device.createBond()) { "系统无法启动配对" }
            withTimeout(90_000) { bonded.await() }
        } finally { context.unregisterReceiver(receiver) }
    }

    /** Write-with-response chunks remain compatible with the default 23-byte ATT MTU. */
    suspend fun write(bytes: ByteArray) = gate.withLock {
        val current = gatt ?: error("请先连接设备")
        val characteristic = rx ?: error("控制通道尚未就绪")
        bytes.asList().chunked(20).forEach { chunk ->
            val value = chunk.toByteArray()
            perform {
                if (Build.VERSION.SDK_INT >= 33) current.writeCharacteristic(characteristic, value, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) == BluetoothStatusCodes.SUCCESS
                else { characteristic.writeType = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT; characteristic.value = value; current.writeCharacteristic(characteristic) }
            }
        }
    }

    /** Idempotent cleanup. OS bonds intentionally survive normal disconnection. */
    fun close() {
        closing = true
        gatt?.disconnect(); gatt?.close(); gatt = null; rx = null
    }
}
