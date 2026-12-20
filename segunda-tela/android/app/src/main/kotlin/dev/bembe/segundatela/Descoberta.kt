package dev.bembe.segundatela

import android.content.Context
import android.net.wifi.WifiManager
import android.util.Log
import dev.bembe.segundatela.protocolo.Anuncio
import dev.bembe.segundatela.protocolo.Protocolo
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.Inet6Address
import java.net.InetSocketAddress
import java.net.SocketTimeoutException

/**
 * Escuta os anúncios do PS5 (broadcast UDP na porta 9300). Segura um MulticastLock enquanto roda: sem ele muitos
 * aparelhos jogam o broadcast fora com a tela ligada.
 */
class Descoberta(context: Context) {
    private val wifi = context.applicationContext.getSystemService(WifiManager::class.java)

    fun rodar(
        escopo: CoroutineScope,
        aoAchar: (ip: String, anuncio: Anuncio) -> Unit,
        aoProblema: (String?) -> Unit,
    ): Job = escopo.launch(Dispatchers.IO) {
        val trava = try {
            wifi?.createMulticastLock("segunda-tela")?.apply {
                setReferenceCounted(false)
                acquire()
            }
        } catch (e: SecurityException) {
            Log.w(TAG, "Sem MulticastLock: $e")
            null
        }
        try {
            while (isActive) {
                try {
                    DatagramSocket(null).use { s ->
                        s.reuseAddress = true
                        s.broadcast = true
                        s.soTimeout = 500 // para olhar o cancelamento
                        s.bind(InetSocketAddress(Protocolo.PORTA_DESCOBERTA))
                        aoProblema(null)
                        val buffer = ByteArray(512)
                        val pacote = DatagramPacket(buffer, buffer.size)
                        while (isActive) {
                            pacote.length = buffer.size
                            try {
                                s.receive(pacote)
                            } catch (_: SocketTimeoutException) {
                                continue
                            }
                            val anuncio = Anuncio.ler(buffer, 0, pacote.length) ?: continue
                            val origem = pacote.address ?: continue
                            if (origem is Inet6Address) continue // o PS5 anuncia em IPv4
                            val ip = origem.hostAddress ?: continue
                            aoAchar(ip, anuncio)
                        }
                    }
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    // IOException (porta ocupada, sem rede) ou SecurityException (sem permissão de rede local)
                    Log.w(TAG, "Descoberta: $e")
                    aoProblema("Não deu para escutar a porta UDP ${Protocolo.PORTA_DESCOBERTA}: ${e.message}")
                    delay(2000)
                }
            }
        } finally {
            trava?.release()
        }
    }
}
