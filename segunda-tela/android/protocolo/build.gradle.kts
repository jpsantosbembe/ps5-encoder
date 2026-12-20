// Protocolo da segunda tela (../PROTOCOLO.md) em Kotlin puro: sem Android, testado na JVM.
plugins { kotlin("jvm"); `java-library` }
kotlin { jvmToolchain(21) }
dependencies {
    testImplementation(kotlin("test-junit"))
}
